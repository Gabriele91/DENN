#include "Denn/Parameters.h"
#include "Denn/Denn/Solver.h"
#include <fstream>
#include <cstdlib>

namespace Denn
{
    Solver::Solver(Instance&	instance, const Parameters&   params)
	: m_paramters(params)
	, m_main_random(instance.random_engine())
    , m_thpool(instance.thread_pool())
	//eval funcs
	, m_loss_function(instance.loss_function())
	, m_validation_function(instance.validation_function())
	, m_test_function(instance.test_function())
	//networks
	, m_start_network(instance.neural_network())
	//dataset
	, m_dataset_loader(&instance.dataset_loader())
	, m_dataset_batch(&instance.dataset_loader())
	//output
	, m_output(RuntimeOutputFactory::create(*params.m_runtime_output_type, 
											 instance.output_stream(), *this))
	{
	}

	//Init solver
    bool Solver::init()
    {		
        //success flag
		if(m_dataset_loader == nullptr) 
		{
			return false;
		}
		//read the validation set only once
		m_dataset_loader->read_validation(m_validation);
		//init test set
		if(*parameters().m_batch_offset <= 0)
			m_dataset_batch.start_read_batch(*parameters().m_batch_size, *parameters().m_batch_size);
		else
			m_dataset_batch.start_read_batch(*parameters().m_batch_size, *parameters().m_batch_offset);
		//init random engine
		m_main_random.reinit(*parameters().m_seed);
		//selection type
		m_selection = SelectionType::get(*parameters().m_selection_type);
		//coevolution update mode
		m_update = UpdateNetwork::get(*parameters().m_conet_update);
		//gen clamp functions
		m_clamp_function = gen_clamp_func();
		//clear random engines
		m_population_random.clear();
		//conet build mode
		int split_type = SplitNetwork::get(*parameters().m_conet_split);
		//vecotr np
		PopulationDescription popdecs;
		switch (split_type)
		{
		default:
		case SplitNetwork::SN_MATRIX: popdecs = matrix_sub_population(); break;
		case SplitNetwork::SN_LAYER: popdecs = layer_sub_population(); break;
		case SplitNetwork::SN_ONE: popdecs = one_sub_population(); break;
		case SplitNetwork::SN_NEURON: popdecs = neuron_sub_population(); break;
		}
		//get np
		const size_t max_np = compute_max_np(popdecs); //init current_np();
		//min size
		if (!max_np) return false;
		//total number of individuals (a random engine and a network for each one)
		size_t total_np = 0;
		for (auto& desc : popdecs)
		{
			total_np += desc.m_np;
		}
		//init random engines
		for(size_t i=0; i != total_np ;++i)
			m_population_random.emplace_back(random().uirand());
		//conet build mode
		best.build_type = BuildNetwork::get(*parameters().m_conet_build);
		//init attributes
		Attributes attributes
		{
			*parameters().m_default_f,
			*parameters().m_default_cr,
			*parameters().m_perc_of_best,
		};
		//init pop
		m_population = std::make_shared<Population>(popdecs, attributes, m_start_network);
		//slots
		m_subpop_offset.clear();
		{
			size_t offset = 0;
			for (SubPopulation::SPtr subpop : (*m_population))
			{
				m_subpop_offset[subpop.get()] = offset;
				offset += subpop->size();
			}
		}
		//a network for each slot, allocated at the first use 
		//(n.b. with the incremental evaluation most of the slots never use it)
		m_eval_networks.clear();
		m_eval_networks.resize(total_np, nullptr);
        //init 
        PromiseList promises;
		//random init function
		auto thread_random = gen_random_func_thread();
        //parallel
        for (SubPopulation::SPtr subpop : (*m_population)) //for each sub population
        {
			//target parent
			int i_target = 0;
			//list individuals
			auto& parents = subpop->parents();
			//for each individual
            for (auto individual : parents) //for each parents
            {
                auto task = [this, thread_random, individual, i_target]()
                {
                    //build fun
                    auto rand_weight = [=](Scalar weight) -> Scalar
                    { 
                        const Scalar eps = SCALAR_EPS;
                        do weight = thread_random(weight, i_target); while(std::abs(weight) <= eps);
                        return weight;
                    };
                    //init
                    individual->array() = individual->array().unaryExpr(rand_weight);
					individual->eval() = loss_function_worst();
                };
                //parallel or serial
                if (m_thpool)
                {
                    promises.push_back(m_thpool->push_task(task));
                }
                else
                {
                    task();
                }
				//next
				++i_target;
            }
            //wait
            for (auto& p : promises)
            {
                p.wait();
            }
            promises.clear();
        }
		//methods
        for (SubPopulation::SPtr subpop : population())
        {
		    //alloc
            m_e_methods.push_back(EvolutionMethodFactory::create(parameters().m_evolution_type, *this, *subpop));
		    //reset method
		    m_e_methods.back()->start();
        }
		//coevolution context
		m_best_version.assign(population().size(), 0);
		m_context_seen.assign(population().size(), 0);
		m_batch_version = 0;
		//incremental evaluation
		incremental_init();
		//true
		return true;
	}	
	//fit
	const NeuralNetwork& Solver::fit()
	{
		//init all
		if (!init()) return m_start_network;
		//global info
		const size_t const_n_pass = n_pass();
		const size_t const_n_sub_pass = n_sup_pass();
		//default best
		execute_update_best(true);
		//start output
		m_output->start();
		//main loop
		const bool   dump_population = !(*parameters().m_population_dump).empty();
		const size_t dump_every = *parameters().m_population_dump_every;
		const size_t restart_every = *parameters().m_restart_every;
		m_restart_count = 0;
		for (size_t pass = 0; pass != const_n_pass; ++pass)
		{
			execute_a_pass(pass, const_n_sub_pass);
			//dump of the population (analysis)
			if (dump_population)
			{
				const size_t generation = (pass + 1) * const_n_sub_pass;
				const bool   last_pass = (pass + 1) == const_n_pass;
				if (last_pass || (dump_every && generation % dump_every == 0))
				{
					execute_population_dump(generation);
				}
			}
			//restart around the bests (not after the last pass)
			if (restart_every && (pass + 1) != const_n_pass)
			{
				const size_t generation = (pass + 1) * const_n_sub_pass;
				if (generation % restart_every == 0)
				{
					execute_restart();
				}
			}
			//next
			next_batch();
		}
		//force to test on validation 
		if(*parameters().m_last_with_validation && !*parameters().m_use_validation)
		{
			best.eval = validation_function_eval(best.network,/*no training_phase*/ false) ;
		}
		//debug: incremental evaluation error
		if (m_inc_check)
		{
			std::cerr << "incremental max relative error: " 
			          << m_inc_check_max_err     << " (loss), " 
			          << m_inc_check_max_out_err << " (output, vs the context network), " 
			          << m_inc_check_max_w_err   << " (weights, context vs current bests)" 
			          << std::endl;
		}
		//end output
		m_output->end();
		//result
		return *best.network;
	}
	//restart: each sub population keeps its best, the other parents become best + noise,
	//noise = a sample of the initial distribution centered in 0, scaled by restart_decay ^ (restarts done)
	void Solver::execute_restart()
	{
		//noise
		const bool   uniform = *parameters().m_distribution == "uniform";
		const Scalar center = uniform 
							? Scalar(0.5) * (*parameters().m_uniform_min + *parameters().m_uniform_max)
							: Scalar(*parameters().m_normal_mu);
		const Scalar scale = std::pow(*parameters().m_restart_decay, Scalar(m_restart_count));
		auto random_function = gen_random_func_thread();
		const ClampFunction clamp = m_clamp_function;
		const bool minimize = loss_function()->minimize();
		//for each sub population
		for (size_t s = 0; s != population().size(); ++s)
		{
			SubPopulation& subpop = *(*m_population)[s];
			IndividualList& parents = subpop.parents();
			if (parents.size() < 2)
			{
				continue;
			}
			const size_t best_id = subpop.best_parent_id(minimize);
			const Individual& best_ind = *parents[best_id];
			PromiseList promises;
			for (size_t i = 0; i != parents.size(); ++i)
			{
				if (i == best_id)
				{
					continue;
				}
				const size_t slot = global_slot(subpop, i);
				Individual::SPtr individual = parents[i];
				auto task = [&, individual, slot]()
				{
					auto noise = [&](Scalar) -> Scalar
					{
						return scale * (random_function(Scalar(0), slot) - center);
					};
					individual->array() = (best_ind.array() + best_ind.array().unaryExpr(noise)).unaryExpr(clamp);
					individual->eval() = loss_function_worst();
				};
				if (m_thpool)
				{
					promises.push_back(m_thpool->push_task(task));
				}
				else
				{
					task();
				}
			}
			for (auto& p : promises)
			{
				p.wait();
			}
			//reset of the method (F, CR memories and archive), as a new run around the best
			for (auto& parent : parents)
			{
				parent->f()  = parents[best_id]->f();
				parent->cr() = parents[best_id]->cr();
			}
			m_e_methods[s]->start();
		}
		++m_restart_count;
		//evaluation of the new parents 
		//(n.b. with reval_pop_on_batch it is done at the start of the next pass)
		if (!*parameters().m_reval_pop_on_batch)
		{
			loss_function_eval_all();
		}
	}
	//dump of the population, a binary file (little endian):
	//header: "CDPOP001", uint64 generation, uint64 sizeof(Scalar), uint64 number of sub populations
	//for each sub population: 
	//	uint64 np, uint64 dim, uint64 best parent id, uint64 number of map entries,
	//	map entries (uint64 layer, matrix, offset, size),
	//	for each parent: double eval, double f, double cr, dim * Scalar weights
	void Solver::execute_population_dump(size_t generation) const
	{
		const std::string path = *parameters().m_population_dump + "_g" + std::to_string(generation) + ".bin";
		std::ofstream file(path, std::ios::binary);
		if (!file.is_open())
		{
			std::cerr << "population dump: can't open " << path << std::endl;
			return;
		}
		auto write_u64 = [&file](uint64_t value)
		{
			file.write(reinterpret_cast<const char*>(&value), sizeof(uint64_t));
		};
		auto write_f64 = [&file](double value)
		{
			file.write(reinterpret_cast<const char*>(&value), sizeof(double));
		};
		file.write("CDPOP001", 8);
		write_u64(generation);
		write_u64(sizeof(Scalar));
		write_u64(population().size());
		for (const auto& subpop : population())
		{
			const IndividualList& parents = subpop->parents();
			const size_t dim = parents.size() ? size_t(parents[0]->array().size()) : 0;
			write_u64(parents.size());
			write_u64(dim);
			write_u64(parents.size() ? subpop->best_parent_id(loss_function()->minimize()) : 0);
			write_u64(subpop->map().size());
			for (const auto& entry : subpop->map())
			{
				write_u64(entry.first);
				write_u64(entry.second);
				write_u64(entry.offset);
				write_u64(entry.size);
			}
			for (const auto& parent : parents)
			{
				write_f64(parent->eval());
				write_f64(parent->f());
				write_f64(parent->cr());
				file.write(reinterpret_cast<const char*>(parent->array().data()), sizeof(Scalar) * dim);
			}
		}
	}
	//Denn
	void Solver::execute_a_pass(size_t pass, size_t n_sub_pass)
	{
		///////////////////////////////////////////////////////////////////
		if (*parameters().m_reval_pop_on_batch || pass == 0) 
			loss_function_eval_all();
		///////////////////////////////////////////////////////////////////
		//output
		m_output->start_a_pass();
		//start pass
		for(auto emethod : evolution_methods())
			emethod->start_a_gen_pass();
		//sub pass
		for (size_t sub_pass = 0; sub_pass != n_sub_pass; ++sub_pass)
		{
			execute_a_sub_pass(pass, sub_pass);
			//execute statistics
			execute_statistics(pass, sub_pass);
		}
		//end pass
		for(auto emethod : evolution_methods())
			emethod->end_a_gen_pass();
		//update context
		execute_update_best();
		//output
		m_output->end_a_pass();
	}
	void Solver::execute_a_sub_pass(size_t pass, size_t sub_pass)
	{
		//output
		m_output->start_a_sub_pass();
		//pass
		execute_pass();
		//output
		m_output->end_a_sub_pass();
	}
	void Solver::execute_pass()
	{
		if (m_update == UpdateNetwork::UN_SEQ && population().size() > 1)
		{
			execute_pass_seq();
		}
		else
		{
			execute_pass_sync();
		}
	}
	//all the sub populations create the sons against the bests of the previous generation
	void Solver::execute_pass_sync()
	{
		//bests before the start of the methods
		std::vector<BestTrack> before;
		for (size_t s = 0; s < population().size(); ++s)
		{
			before.push_back(best_track(s));
		}
		//start (n.b. a method can sort its parents, and with the same evals the best can change)
		for (auto emethod : m_e_methods)
		{
			emethod->start_a_subgen_pass();
		}
		for (size_t s = 0; s < population().size(); ++s)
		{
			best_track_update(s, before[s]);
			before[s] = best_track(s);
		}
		//context
		incremental_update_cache();
		//step
		for (size_t s = 0; s < population().size(); ++s)    
		{
			//ref
			EvolutionMethod* emethod = m_e_methods[s].get();
			SubPopulation* subpop = population()[s].get();
			//subpop
			for (size_t i = 0; i < subpop->size(); ++i)
			{
				if (m_thpool)
				{
					m_promises.push_back(m_thpool->push_task([emethod, i, subpop]()
					{
						emethod->create_a_individual(i, *(*subpop)[i].son());
					}));
				}
				else
				{
					emethod->create_a_individual(i, *(*subpop)[i].son());
				}
			}
		}
		//wait
		for (auto& promise : m_promises)
		{
			promise.wait();
		}
		m_promises.clear();
		//end 
		for (auto emethod : m_e_methods)
		{
			emethod->selection();		
			emethod->end_a_subgen_pass();
		}
		//changes of the bests
		for (size_t s = 0; s < population().size(); ++s)
		{
			best_track_update(s, before[s]);
		}
	}
	//track the changes of the best of a sub population
	Solver::BestTrack Solver::best_track(size_t subpop_id) const
	{
		const SubPopulation& subpop = *population()[subpop_id];
		BestTrack track;
		track.id   = subpop.best_parent_id(loss_function()->minimize());
		track.ptr  = subpop.parents()[track.id].get();
		track.eval = subpop.parents()[track.id]->eval();
		return track;
	}
	void Solver::best_track_update(size_t subpop_id, const BestTrack& before)
	{
		//mean build: the context does not depend on the bests (see refresh_mean_context)
		if (best.build_type == BuildNetwork::BN_MEAN)
		{
			return;
		}
		BestTrack after = best_track(subpop_id);
		if (after.id != before.id || after.ptr != before.ptr || after.eval != before.eval)
		{
			++m_best_version[subpop_id];
		}
	}
	//context of a sub population: the versions of the bests of the other sub populations
	size_t Solver::context_of(size_t subpop_id) const
	{
		size_t context = 0;
		for (size_t s = 0; s < m_best_version.size(); ++s)
		{
			if (s != subpop_id)
			{
				context += m_best_version[s];
			}
		}
		return context;
	}
	//evaluate again the parents of a sub population against the current bests of the others
	void Solver::reeval_sub_population(size_t subpop_id)
	{
		//context
		incremental_update_cache();
		//eval
		SubPopulation* subpop = population()[subpop_id].get();
		for (size_t i = 0; i < subpop->size(); ++i)
		{
			auto parent = (*subpop)[i].parent();
			auto task = [this, parent, i]()
			{
				parent->eval() = loss_function_eval(*parent, i);
			};
			if (m_thpool)
			{
				m_promises.push_back(m_thpool->push_task(task));
			}
			else
			{
				task();
			}
		}
		//wait
		for (auto& promise : m_promises)
		{
			promise.wait();
		}
		m_promises.clear();
		//now the parents are evaluated in the current context
		m_context_seen[subpop_id] = context_of(subpop_id);
	}
	//one sub population at time: parents and sons are always compared in the same context,
	//and each sub population sees the bests already updated in this generation
	void Solver::execute_pass_seq()
	{
		for (size_t s = 0; s < population().size(); ++s)    
		{
			//ref
			EvolutionMethod* emethod = m_e_methods[s].get();
			SubPopulation* subpop = population()[s].get();
			//best before
			BestTrack before = best_track(s);
			//the bests of the others are changed: the evals of the parents are old
			if (m_context_seen[s] != context_of(s)) 
			{
				reeval_sub_population(s);
			}
			//start (n.b. a method can sort its parents)
			emethod->start_a_subgen_pass();
			//a new best (reeval or sort) changes the context of the others
			best_track_update(s, before);
			before = best_track(s);
			//context
			incremental_update_cache();
			//sons
			for (size_t i = 0; i < subpop->size(); ++i)
			{
				if (m_thpool)
				{
					m_promises.push_back(m_thpool->push_task([emethod, i, subpop]()
					{
						emethod->create_a_individual(i, *(*subpop)[i].son());
					}));
				}
				else
				{
					emethod->create_a_individual(i, *(*subpop)[i].son());
				}
			}
			//wait
			for (auto& promise : m_promises)
			{
				promise.wait();
			}
			m_promises.clear();
			//selection
			emethod->selection();		
			emethod->end_a_subgen_pass();
			//best after
			best_track_update(s, before);
		}
	}
	//eval
	void Solver::loss_function_eval_all()
	{
		//context
		incremental_update_cache();
		//n.b. the new evals are written in a buffer and assigned at the end:
		//the networks of an individual can use the best parents of the other sub populations
		std::vector< std::vector<Scalar> > evals;
		for (SubPopulation::SPtr subpop : population()) 
		{
			evals.emplace_back(subpop->size(), loss_function_worst());
		}
		//eval
		size_t s = 0;
		for (SubPopulation::SPtr subpop : population()) 
		{
			for (size_t i = 0; i < subpop->size(); ++i)
			{
				auto parent = (*subpop)[i].parent();
				Scalar* out = &evals[s][i];
				auto task = [this, parent, i, out]()
				{
					*out = loss_function_eval(*parent, i);
				};
				if (m_thpool)
				{
					m_promises.push_back(m_thpool->push_task(task));
				}
				else
				{
					task();
				}
			}
			++s;
		}
		//wait
		for (auto& promise : m_promises)
		{
			promise.wait();
		}
		m_promises.clear();
		//all the parents are evaluated against the same bests (the current ones)
		std::vector<BestTrack> before;
		for (size_t c = 0; c < population().size(); ++c)
		{
			before.push_back(best_track(c));
			m_context_seen[c] = context_of(c);
		}
		//assign
		s = 0;
		for (SubPopulation::SPtr subpop : population()) 
		{
			for (size_t i = 0; i < subpop->size(); ++i)
			{
				subpop->parents()[i]->eval() = evals[s][i];
			}
			++s;
		}
		//a new best changes the context of the others
		for (size_t c = 0; c < population().size(); ++c)
		{
			best_track_update(c, before[c]);
		}
	}
	void Solver::execute_update_best(bool first)
	{
		//mean build: new context for the next pass
		if (best.build_type == BuildNetwork::BN_MEAN)
		{
			refresh_mean_context();
		}
		std::vector< NeuralNetwork::SPtr > nets;
		switch (GlobalSelectionNetwork::get(*parameters().m_conet_select))
		{
		default:
		case GlobalSelectionNetwork::GN_BEST:
		{
			nets.push_back(build_neural());
		}
		break;
		case GlobalSelectionNetwork::GN_LINE:
		{
			nets = build_line_np_neural();
		}
		break;
		case GlobalSelectionNetwork::GN_CROSS:
		{
			nets = build_cross_np_neural();
		}
		break;
		}

		//the mean network of the populations as a candidate
		if (*parameters().m_conet_select_mean)
		{
			nets.push_back(build_mean_neural());
		}
		//revalue the best of the best on the current batch (as in DENN),
		//otherwise best.eval is a stale value computed on an old batch
		const bool use_validation = *parameters().m_use_validation;
		if (!first && best.network && !use_validation)
		{
			best.eval = loss_function_eval(best.network, false);
		}
		//the validation set (read once in init)
		const DataSetScalar& validation = m_validation;
		//eval all networks (in parallel if it is possible)
		std::vector<Scalar> evals(nets.size());
		auto eval_task = [&](size_t i)
		{
			Scalar eval = use_validation
						? (*validation_function())(*nets[i], validation, false)
						: (*loss_function())(*nets[i], current_batch(), false);
			//safe, nan = worst
			if (std::isnan(eval))
			{
				eval = use_validation ? validation_function_worst() : loss_function_worst();
			}
			evals[i] = eval;
		};
		if (m_thpool && nets.size() > 1)
		{
			PromiseList promises;
			for (size_t i = 0; i != nets.size(); ++i)
			{
				promises.push_back(m_thpool->push_task([&eval_task, i]()
				{
					eval_task(i);
				}));
			}
			for (auto& p : promises)
			{
				p.wait();
			}
		}
		else
		{
			for (size_t i = 0; i != nets.size(); ++i)
			{
				eval_task(i);
			}
		}
		//debug: log of the selection (CODENN_SELECT_LOG=1)
		static const bool select_log = std::getenv("CODENN_SELECT_LOG") != nullptr;
		const NeuralNetwork::SPtr saved_network = best.network;
		const Scalar saved_eval = best.eval;
		//select
		int replaced_by = -1;
		for (size_t i = 0; i != nets.size(); ++i)
		{
			const Scalar eval = evals[i];
			//compare
			if ((use_validation && validation_function_compare(eval, best.eval)) 
			|| (!use_validation && loss_function_compare(eval, best.eval)) 
			|| first)
			{
				best.eval = eval;
				best.network = nets[i];
				first = false;
				replaced_by = int(i);
			}
		}
		if (select_log && saved_network)
		{
			//distance (rms of the weights) between the first candidate and the saved network
			double sum2 = 0.0;
			size_t count = 0;
			const NeuralNetwork& a = *nets[0];
			const NeuralNetwork& b = *saved_network;
			for (size_t l = 0; l != a.size(); ++l)
			{
				for (size_t m = 0; m != a[l].size(); ++m)
				{
					sum2 += double((a[l][m].array() - b[l][m].array()).square().sum());
					count += size_t(a[l][m].size());
				}
			}
			std::cerr << "select: saved " << saved_eval;
			for (size_t i = 0; i != nets.size(); ++i)
			{
				std::cerr << (i == 0 ? " candidates " : " ") << evals[i];
			}
			std::cerr << " replaced_by " << replaced_by
			          << " rms(candidate0 - saved) " << (count ? std::sqrt(sum2 / double(count)) : 0.0)
			          << std::endl;
		}
	}

}