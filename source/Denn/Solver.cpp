#include "Denn/Parameters.h"
#include "Denn/Denn/Solver.h"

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
		if(m_dataset_loader == nullptr) return false;
		//init test set
		if(*parameters().m_batch_offset <= 0)
			m_dataset_batch.start_read_batch(*parameters().m_batch_size, *parameters().m_batch_size);
		else
			m_dataset_batch.start_read_batch(*parameters().m_batch_size, *parameters().m_batch_offset);
		//init random engine
		m_main_random.reinit(*parameters().m_seed);
		//selection type
		m_selection = SelectionType::get(*parameters().m_selection_type);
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
		}
		//get np
		const size_t max_np = compute_max_np(popdecs); //init current_np();
		//min size
		if (!max_np) return false;
		//total number of individuals (a random engine and a network for each one)
		size_t total_np = 0;
		for(auto& desc : popdecs) total_np += desc.m_np;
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
		//a network for each slot
		m_eval_networks.clear();
		for(size_t i=0; i != total_np ;++i)
		{
			m_eval_networks.push_back(m_start_network.copy());
			m_eval_networks.back()->random() = &random(i);
		}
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
                if (m_thpool) promises.push_back(m_thpool->push_task(task));
                else          task();
				//next
				++i_target;
            }
            //wait
            for (auto& p : promises) p.wait();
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
		for (size_t pass = 0; pass != const_n_pass; ++pass)
		{
			execute_a_pass(pass, const_n_sub_pass);
			//next
			next_batch();
		}
		//force to test on validation 
		if(*parameters().m_last_with_validation && !*parameters().m_use_validation)
		{
			best.eval = validation_function_eval(best.network,/*no training_phase*/ false) ;
		}
		//end output
		m_output->end();
		//result
		return *best.network;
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
		#if 0
		//it ev
		auto it_emethod = m_e_methods.begin();
		//execute
		for (SubPopulation::SPtr subpop : population())           
		{
			//ref
			EvolutionMethod* emethod = (*it_emethod).get();
			//start
			emethod->start_a_subgen_pass();
			//alloc promises
			m_promises.resize(subpop->size());
			//subpop
			for (size_t i = 0; i < subpop->size(); ++i)
			{
				m_promises[i] = m_thpool->push_task([emethod, i, subpop]()
				{
					emethod->create_a_individual(i, *(*subpop)[i].son());
				});
			}
			//wait
			for (auto& promise : m_promises) promise.wait();
			//swap
			emethod->selection();		
			emethod->end_a_subgen_pass();
			//next
			++it_emethod;
		}
		#else 	
		//start
		for(auto emethod : m_e_methods)
			emethod->start_a_subgen_pass();
		//step
		for (int i = 0; i < population().size(); ++i)    
		{
			//ref
			EvolutionMethod* emethod = m_e_methods[i].get();
			SubPopulation* subpop = population()[i].get();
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
		for (auto& promise : m_promises) promise.wait();
		m_promises.clear();
		//end 
		for(auto emethod : m_e_methods)
		{
			emethod->selection();		
			emethod->end_a_subgen_pass();
		}
		#endif
	}
	//eval
	void Solver::loss_function_eval_all()
	{
		//n.b. the new evals are written in a buffer and assigned at the end:
		//the networks of an individual can use the best parents of the other sub populations
		std::vector< std::vector<Scalar> > evals;
		for (SubPopulation::SPtr subpop : population()) 
			evals.emplace_back(subpop->size(), loss_function_worst());
		//eval
		size_t s = 0;
		for (SubPopulation::SPtr subpop : population()) 
		{
			for (size_t i = 0; i < subpop->size(); ++i)
			{
				auto parent = (*subpop)[i].parent();
				Scalar* out = &evals[s][i];
				auto task = [this, parent, i, out]() { *out = loss_function_eval(*parent, i); };
				if (m_thpool) m_promises.push_back(m_thpool->push_task(task));
				else          task();
			}
			++s;
		}
		//wait
		for (auto& promise : m_promises) promise.wait();
		m_promises.clear();
		//assign
		s = 0;
		for (SubPopulation::SPtr subpop : population()) 
		{
			for (size_t i = 0; i < subpop->size(); ++i)
				subpop->parents()[i]->eval() = evals[s][i];
			++s;
		}
	}
	void Solver::execute_update_best(bool first)
	{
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

		//revalue the best of the best on the current batch (as in DENN),
		//otherwise best.eval is a stale value computed on an old batch
		const bool use_validation = *parameters().m_use_validation;
		if (!first && best.network && !use_validation)
		{
			best.eval = loss_function_eval(best.network, false);
		}
		//read the validation set only once
		DataSetScalar validation;
		if (use_validation) m_dataset_loader->read_validation(validation);
		//eval all networks (in parallel if it is possible)
		std::vector<Scalar> evals(nets.size());
		auto eval_task = [&](size_t i)
		{
			Scalar eval = use_validation
						? (*validation_function())(*nets[i], validation, false)
						: (*loss_function())(*nets[i], current_batch(), false);
			//safe, nan = worst
			if (std::isnan(eval)) eval = use_validation ? validation_function_worst() : loss_function_worst();
			evals[i] = eval;
		};
		if (m_thpool && nets.size() > 1)
		{
			PromiseList promises;
			for (size_t i = 0; i != nets.size(); ++i)
				promises.push_back(m_thpool->push_task([&eval_task, i]() { eval_task(i); }));
			for (auto& p : promises) p.wait();
		}
		else
		{
			for (size_t i = 0; i != nets.size(); ++i) eval_task(i);
		}
		//select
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
			}
		}
	}

}