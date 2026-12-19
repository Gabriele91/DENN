#include "Denn/Parameters.h"
#include "Denn/Denn/Solver.h"
#include "Denn/Layer/FullyConnected.h"
#include "Denn/Layer/Activations.h"
#include "Denn/Layer/Dropout.h"
#include <cstdlib>
#include <algorithm>
#include <iostream>

//////////////////////////////////////////////////////////////////////////////////////////
// Incremental evaluation of an individual of a sub population.
//
// All the individuals of a sub population are evaluated in the same context: the network
// built with the bests of the other sub populations (conet_build "best"). So the output of
// each layer of that network on the current batch is computed once (the cache) and an
// individual changes only a part of it:
//
//  - the layers before the layer of the sub population are not computed (prefix in cache);
//  - in the layer of the sub population only the units (rows) changed are computed
//    (one row for the neuron split, a bias add for the bias split);
//  - the changed rows ("dirty" rows) are propagated: an element-wise activation is applied
//    only to the dirty rows, the next fully connected layer is updated with a rank-k
//    correction, then all the following layers are computed as usual.
//
// The same code works for every split: when nothing can be saved (split "one", or a block
// that changes all the first layer) the sub population uses the usual full evaluation.
//
// Debug: with the environment variable CODENN_INC_CHECK each incremental evaluation is
// compared with the full evaluation (the max errors are printed at the end of the fit).
//////////////////////////////////////////////////////////////////////////////////////////
namespace Denn
{
	//state of a thread: its own copy of the network of the bests (the layers have an internal
	//output buffer, so they can't be shared between threads) and the work buffers
	struct IncrementalThreadState
	{
		const void*         owner{ nullptr };
		size_t              key{ size_t(-1) };
		NeuralNetwork::SPtr network;
		Matrix              buffer[2];
		Matrix              gather;
		Matrix              gather_w;
	};
	static thread_local IncrementalThreadState s_inc_thread;

	static bool is_elementwise(const Layer& layer)
	{
		return dynamic_cast<const Sigmoid*>(&layer)
			|| dynamic_cast<const ReLU*>(&layer)
			|| dynamic_cast<const LeakyReLU*>(&layer);
	}

	static void gather_rows(const Matrix& in, const std::vector<int>& rows, Matrix& out)
	{
		out.resize(rows.size(), in.cols());
		for (size_t r = 0; r < rows.size(); ++r)
		{
			out.row(r) = in.row(rows[r]);
		}
	}

	//copy the blocks of an individual into a network (as Individual::copy_to)
	static void write_blocks(const Individual& ind, NeuralNetwork& nn)
	{
		size_t offset = 0;
		for (auto pair : *ind.map())
		{
			auto data = nn[pair.first][pair.second];
			const size_t size = pair.block_size(nn);
			std::copy_n(ind.array().data() + offset, size, data.data() + pair.offset);
			offset += size;
		}
	}

	//restore the blocks of an individual from an other network
	static void restore_blocks(const Individual& ind, NeuralNetwork& nn, const NeuralNetwork& from)
	{
		for (auto pair : *ind.map())
		{
			auto data = nn[pair.first][pair.second];
			auto src = from[pair.first][pair.second];
			const size_t size = pair.block_size(nn);
			std::copy_n(src.data() + pair.offset, size, data.data() + pair.offset);
		}
	}

	void Solver::incremental_init()
	{
		m_inc_plans.clear();
		m_inc_cache = IncrementalCache();
		m_inc_check = std::getenv("CODENN_INC_CHECK") != nullptr;
		m_inc_check_max_err = 0;
		m_inc_check_max_out_err = 0;
		m_inc_check_max_w_err = 0;
		//global conditions
		if (!*parameters().m_conet_incremental)
		{
			return;
		}
		if (population().size() < 2)
		{
			return;
		}
		if (best.build_type != BuildNetwork::BN_BEST && best.build_type != BuildNetwork::BN_MEAN)
		{
			return;
		}
		for (size_t l = 0; l < m_start_network.size(); ++l)
		{
			if (dynamic_cast<const Dropout*>(&m_start_network[l]))
			{
				return;
			}
		}
		//a plan for each sub population
		for (auto subpop : population())
		{
			IncrementalPlan plan;
			const IndividualMap& map = subpop->map();
			if (!map.size())
			{
				continue;
			}
			//only a layer
			bool one_layer = true;
			for (auto pair : map)
			{
				one_layer &= pair.first == map.m_indexs[0].first;
			}
			if (!one_layer)
			{
				continue;
			}
			plan.layer = map.m_indexs[0].first;
			//only fully connected
			auto* fc = dynamic_cast<const FullyConnected*>(&m_start_network[plan.layer]);
			if (!fc)
			{
				continue;
			}
			//units changed
			const size_t n_in  = m_start_network[plan.layer][0].rows();
			const size_t n_out = m_start_network[plan.layer][0].cols();
			std::vector<bool> w(n_out, false);
			std::vector<bool> b(n_out, false);
			for (auto pair : map)
			{
				const size_t size = pair.block_size(m_start_network);
				if (!size)
				{
					continue;
				}
				if (pair.second == 0)
				{
					//weights (column-major, a column for each unit)
					for (size_t u = pair.offset / n_in; u <= (pair.offset + size - 1) / n_in; ++u)
					{
						w[u] = true;
					}
				}
				else
				{
					//bias
					for (size_t u = pair.offset; u < pair.offset + size; ++u)
					{
						b[u] = true;
					}
				}
			}
			for (size_t u = 0; u < n_out; ++u)
			{
				if (w[u])
				{
					plan.rows_w.push_back(int(u));
				}
				else if (b[u])
				{
					plan.rows_b.push_back(int(u));
				}
			}
			//something to save?
			plan.enabled = plan.layer > 0 || plan.rows_w.size() < n_out;
			m_inc_plans[subpop.get()] = plan;
		}
	}

	size_t Solver::incremental_key() const
	{
		size_t key = m_batch_version;
		for (auto version : m_best_version)
		{
			key += version;
		}
		return key;
	}

	void Solver::incremental_update_cache()
	{
		if (m_inc_plans.empty())
		{
			return;
		}
		const size_t key = incremental_key();
		if (m_inc_cache.key == key && m_inc_cache.network)
		{
			return;
		}
		//network of the bests
		m_inc_cache.network = build_neural();
		//outputs
		m_inc_cache.network->feedforward(current_batch().features());
		m_inc_cache.outputs.resize(m_inc_cache.network->size());
		for (size_t l = 0; l < m_inc_cache.network->size(); ++l)
		{
			m_inc_cache.outputs[l] = (*m_inc_cache.network)[l].ff_output();
		}
		m_inc_cache.key = key;
	}

	bool Solver::incremental_enabled(const Individual& ind) const
	{
		if (m_inc_plans.empty() || !ind.subpopulation())
		{
			return false;
		}
		if (m_inc_cache.key != incremental_key() || !m_inc_cache.network)
		{
			return false;
		}
		auto it = m_inc_plans.find(ind.subpopulation());
		return it != m_inc_plans.end() && it->second.enabled;
	}

	Scalar Solver::incremental_eval(Individual& ind) const
	{
		const IncrementalPlan& plan = m_inc_plans.find(ind.subpopulation())->second;
		const std::vector<Matrix>& cache = m_inc_cache.outputs;
		const NeuralNetwork& ctx = *m_inc_cache.network;
		IncrementalThreadState& ts = s_inc_thread;
		//sync the network of this thread with the context
		if (ts.owner != this || ts.key != m_inc_cache.key || !ts.network)
		{
			if (ts.owner != this || !ts.network || ts.network->size() != ctx.size())
			{
				ts.network = ctx.copy();
			}
			else
			{
				for (size_t l = 0; l < ctx.size(); ++l)
				{
					for (size_t m = 0; m < ctx[l].size(); ++m)
					{
						(*ts.network)[l][m] = ctx[l][m];
					}
				}
			}
			ts.owner = this;
			ts.key = m_inc_cache.key;
		}
		NeuralNetwork& nn = *ts.network;
		const size_t n_layers = nn.size();
		const size_t l0 = plan.layer;
		const Matrix& input = l0 == 0 ? current_batch().features() : cache[l0 - 1];
		//write the individual
		write_blocks(ind, nn);
		/////////////////////////////////////////////////////////////////
		// layer of the sub population
		const Matrix* cur = nullptr;
		int buf = 0;
		std::vector<int> dirty;
		bool all_dirty = false;
		{
			auto W  = nn[l0][0];
			auto B  = nn[l0][1];
			auto Bc = ctx[l0][1];
			const size_t n_out = W.cols();
			if (plan.rows_w.size() * 2 > n_out)
			{
				//many units: usual layer
				cur = &nn[l0].feedforward(input);
				all_dirty = true;
			}
			else
			{
				Matrix& out = ts.buffer[buf];
				buf ^= 1;
				out = cache[l0];
				//units with new weights
				for (int u : plan.rows_w)
				{
					out.row(u).noalias() = W.col(u).transpose() * input;
					out.row(u).array() += B(u, 0);
				}
				//units with only a new bias
				for (int u : plan.rows_b)
				{
					out.row(u).array() += B(u, 0) - Bc(u, 0);
				}
				cur = &out;
				dirty = plan.rows_w;
				dirty.insert(dirty.end(), plan.rows_b.begin(), plan.rows_b.end());
				all_dirty = dirty.size() == n_out;
			}
		}
		//restore the network of this thread
		restore_blocks(ind, nn, ctx);
		/////////////////////////////////////////////////////////////////
		// next layers
		for (size_t l = l0 + 1; l < n_layers; ++l)
		{
			Layer& layer = nn[l];
			if (all_dirty)
			{
				//usual layer
				cur = &layer.feedforward(*cur);
			}
			else if (is_elementwise(layer))
			{
				//only the dirty rows
				gather_rows(*cur, dirty, ts.gather);
				const Matrix& act = layer.feedforward(ts.gather);
				Matrix& out = ts.buffer[buf];
				buf ^= 1;
				out = cache[l];
				for (size_t r = 0; r < dirty.size(); ++r)
				{
					out.row(dirty[r]) = act.row(r);
				}
				cur = &out;
			}
			else if (dynamic_cast<FullyConnected*>(&layer) && dirty.size() * 2 < size_t(cur->rows()))
			{
				//rank-k correction: out = cache + W[dirty,:]' * (in[dirty,:] - in_cache[dirty,:])
				auto W = layer[0];
				gather_rows(*cur, dirty, ts.gather);
				for (size_t r = 0; r < dirty.size(); ++r)
				{
					ts.gather.row(r) -= cache[l - 1].row(dirty[r]);
				}
				ts.gather_w.resize(dirty.size(), W.cols());
				for (size_t r = 0; r < dirty.size(); ++r)
				{
					ts.gather_w.row(r) = W.row(dirty[r]);
				}
				Matrix& out = ts.buffer[buf];
				buf ^= 1;
				out = cache[l];
				out.noalias() += ts.gather_w.transpose() * ts.gather;
				cur = &out;
				all_dirty = true;
			}
			else
			{
				//usual layer
				cur = &layer.feedforward(*cur);
				all_dirty = true;
			}
		}
		/////////////////////////////////////////////////////////////////
		Scalar eval = (*loss_function())(*cur, current_batch());
		//debug: compare the output with the full forward of the context network
		if (m_inc_check)
		{
			Matrix inc_out = *cur;
			write_blocks(ind, nn);
			const Matrix& full_out = nn.feedforward(current_batch().features());
			Scalar err = (full_out - inc_out).cwiseAbs().maxCoeff();
			restore_blocks(ind, nn, ctx);
			std::lock_guard<std::mutex> lock(m_inc_check_mutex);
			m_inc_check_max_out_err = std::max(m_inc_check_max_out_err, err);
		}
		return eval;
	}

	//debug: compare the incremental evaluation with the full evaluation
	void Solver::incremental_check(Individual& ind, size_t thread_id, Scalar eval) const
	{
		//full evaluation
		auto full_nn = build_neural_network(ind, thread_id);
		Scalar full = (*loss_function())(*full_nn, current_batch());
		Scalar err = std::abs(full - eval) / std::max(Scalar(1), std::abs(full));
		//the context in cache must be the network of the current bests
		auto ctx = m_inc_cache.network->copy();
		ind.copy_to(*ctx);
		Scalar werr = 0;
		for (size_t l = 0; l < ctx->size(); ++l)
		{
			for (size_t m = 0; m < (*ctx)[l].size(); ++m)
			{
				werr = std::max(werr, Scalar(((*ctx)[l][m] - (*full_nn)[l][m]).cwiseAbs().maxCoeff()));
			}
		}
		//save
		std::lock_guard<std::mutex> lock(m_inc_check_mutex);
		m_inc_check_max_err = std::max(m_inc_check_max_err, err);
		m_inc_check_max_w_err = std::max(m_inc_check_max_w_err, werr);
	}
}
