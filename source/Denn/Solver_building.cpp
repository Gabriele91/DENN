#include "Denn/Parameters.h"
#include "Denn/Denn/Solver.h"

namespace Denn
{
	NeuralNetwork::SPtr Solver::build_neural() const
	{
		NeuralNetwork::SPtr newnn = m_start_network.copy();
		size_t subpop_id = 0;
		for(auto subpop : population())
		{
			Individual::SPtr individual = nullptr;
			switch (best.build_type)
			{
				default:
				case BuildNetwork::BN_BEST:
					individual = subpop->parents()[
						subpop->best_parent_id(loss_function()->minimize())
					];
				break;
				case BuildNetwork::BN_MEAN:
					individual = m_mean_individuals[subpop_id];
				break;
				case BuildNetwork::BN_PBEST:
					individual = subpop->parents()[
						subpop->pbest_parent_id(random(), loss_function()->minimize())
					];
				break;
				case BuildNetwork::BN_ROULETTE:
					individual = subpop->parents()[
						subpop->roulette_wheel_selection_parent_id(random(), loss_function()->minimize())
					];
				break;
				case BuildNetwork::BN_RANDOM:
					individual = subpop->parents()[random().index_rand(subpop->size())];
				break;
			}
			individual->copy_to(*newnn);
			++subpop_id;
		}
		return newnn;
	}
	//mean build: the context of the evaluations is the mean of each sub population,
	//refreshed once per pass (n.b. at the next pass all the parents are evaluated again)
	void Solver::refresh_mean_context()
	{
		m_mean_individuals.resize(population().size());
		for (size_t s = 0; s != population().size(); ++s)
		{
			m_mean_individuals[s] = population()[s]->avg();
			//the context is changed
			++m_best_version[s];
		}
	}
	//the network made by the mean individual of each sub population
	NeuralNetwork::SPtr Solver::build_mean_neural() const
	{
		NeuralNetwork::SPtr newnn = m_start_network.copy();
		for (auto subpop : population())
		{
			Individual::SPtr mean = subpop->avg();
			if (mean)
			{
				mean->copy_to(*newnn);
			}
		}
		return newnn;
	}
	NeuralNetwork::SPtr Solver::build_neural_network(Individual& ind, size_t thread_id) const 
	{
		//the slot of this individual: each slot has its own network and random engine,
		//so there are no allocations and no locks (n.b. a slot is used by one task at a time)
		const size_t slot = ind.subpopulation() 
						  ? global_slot(*ind.subpopulation(), thread_id) 
						  : thread_id;
		NeuralNetwork::SPtr& slot_nn = m_eval_networks[slot];
		if (!slot_nn)
		{
			//first use of the slot (n.b. a slot is used by one task at a time, so no lock is needed)
			slot_nn = m_start_network.copy();
		}
		NeuralNetwork::SPtr newnn = slot_nn;
		Random& slot_random = random(slot);
		newnn->random() = &slot_random;
		//index of the individual inside its own sub population (line build)
		size_t subpop_ind_id = 0;
		if(best.build_type == BuildNetwork::BN_LINE && ind.subpopulation())
		{
			const SubPopulation& own = *ind.subpopulation();
			for(size_t i = 0 ; i < own.size(); ++i)
			{
				if(&ind == own.parents()[i].get() || &ind == own.sons()[i].get())
				{
					subpop_ind_id = i;
					break;
				}
			}
		}
		//pop
		size_t subpop_id = 0;
		for(auto subpop : population())
		{
			//cases
			if(ind.subpopulation() == subpop.get())
			{
				ind.copy_to(*newnn);
			}
			else
			{
				//n.b. during the creation of the sons the parents are not changed, so no lock is needed
				Individual::SPtr individual = nullptr;
				switch (best.build_type)
				{
					default:
					case BuildNetwork::BN_BEST:
						individual = subpop->parents()[
							subpop->best_parent_id(loss_function()->minimize())
						];
					break;
					case BuildNetwork::BN_PBEST:
						individual = subpop->parents()[
							subpop->pbest_parent_id(slot_random, loss_function()->minimize())
						];
					break;
					case BuildNetwork::BN_ROULETTE:
						individual = subpop->parents()[
							subpop->roulette_wheel_selection_parent_id(slot_random, loss_function()->minimize())
						];
					break;
					case BuildNetwork::BN_RANDOM:
						individual = subpop->parents()[slot_random.index_rand(subpop->size())];
					break;
					case BuildNetwork::BN_LINE:
						individual = subpop->parents()[std::min(subpop_ind_id, subpop->size()-1)];
					break;
					case BuildNetwork::BN_MEAN:
						individual = m_mean_individuals[subpop_id];
					break;
				}
				individual->copy_to(*newnn);
			}
			++subpop_id;
		}
		return newnn;
	}

	//all nets
	std::vector<NeuralNetwork::SPtr> Solver::build_line_np_neural() const
	{
		//nests
		std::vector<NeuralNetwork::SPtr>  nets;
		//compute np
		size_t np = compute_min_np(population().description());
		//combine
		for (size_t n = 0; n < np; ++n)
		{
			//copy network
			auto newnn = m_start_network.copy();
			newnn->random() = &random();
			//create the i-network
			for (auto subpop : population())
				subpop->parents()[n]->copy_to(*newnn);
			//..
			nets.push_back(newnn);
		}
		return nets;
	}

	static std::vector<NeuralNetwork::SPtr> gen_cross_neural_networks
	(
		Random& random,
		const NeuralNetwork& start_network,
		const Denn::Population& population,
		size_t spop = 0
	)
	{
		std::vector<NeuralNetwork::SPtr> nnets;
		if(spop == population.size() - 1)
		{
			for (size_t n = 0; n < population[spop]->size(); ++n)
			{
				auto newnn = start_network.copy();
				newnn->random() = &random;
				population[spop]->parents()[n]->copy_to(*newnn);
				nnets.push_back(newnn);
			}
		}
		else 
		{
			std::vector<NeuralNetwork::SPtr>  sub_nnets = gen_cross_neural_networks(random, start_network, population, spop+1);
			for (size_t n = 0; n < population[spop]->size(); ++n)
			{
				for (size_t s = 0; s < sub_nnets.size(); ++s)
				{
					auto newnn = sub_nnets[s]->copy();
					newnn->random() = &random;
					population[spop]->parents()[n]->copy_to(*newnn);
					nnets.push_back(newnn);
				}
			}
		}
		return nnets;
	}

	std::vector<NeuralNetwork::SPtr> Solver::build_cross_np_neural() const
	{
		return gen_cross_neural_networks(random(), m_start_network, population());
	}
}