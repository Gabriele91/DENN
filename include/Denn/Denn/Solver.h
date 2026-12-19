#pragma once
#include <sstream>
#include <iterator>
#include <unordered_map>
#include "Denn/Config.h"
#include "Denn/Instance.h"
#include "Denn/Core/Json.h"
#include "Denn/DataSet/DataSetLoader.h"
#include "Denn/DataSet/TestSetStream.h"
#include "Population.h"
#include "EvolutionMethod.h"
#include "Solver_config.h"

namespace Denn
{

class Solver
{
public:
	////////////////////////////////////////////////////////////////////////
	//Alias
	using RandomFunction       = std::function<Scalar(Scalar)>;
	using RandomFunctionThread = std::function<Scalar(Scalar, size_t)>;
	//Ref mutation crossover
	using ClampFunction = std::function<Scalar(Scalar)>;
	//Vector of random
	using RandomList = std::vector< Random >;
    ////////////////////////////////////////////////////////////////////////
    //init
    Solver(Instance& instance, const Parameters& params);

	//optimize
	virtual const NeuralNetwork& fit();

    //info
	const Parameters& parameters() const;
	const Population& population() const;
	const EvolutionMethodList& evolution_methods() const;
	const ClampFunction& clamp_function() const;
	Scalar clamp_min() const;
	Scalar clamp_max() const;

	//performe selection
	void performe_selection(SubPopulation& sub_pop, bool minimize=true) const;
	void performe_selection(SubPopulation& sub_pop, std::vector<int>& idxs, bool minimize=true) const;

    //random
	Random& random(size_t i) const;
	Random& random() const;
	//global slot of the i-th individual of a sub population (sub population offset + i)
	size_t global_slot(const SubPopulation& subpop, size_t i) const;

    //dataset    
	const DataSetScalar& current_batch() const;
	const DataSetLoader* get_datase_loader() const;

    //eval
	Scalar loss_function_eval(Individual& i, size_t thread_id = 0, bool training_phase=true) const;
	Scalar validation_function_eval(Individual& i, size_t thread_id = 0, bool training_phase=true) const;
	Scalar test_function_eval(Individual& i, size_t thread_id = 0, bool training_phase=true) const;

	Scalar loss_function_eval(NeuralNetwork& n, bool training_phase=true) const;
	Scalar validation_function_eval(NeuralNetwork& n, bool training_phase=true) const;
	Scalar test_function_eval(NeuralNetwork& n, bool training_phase=true) const;

	Scalar loss_function_eval(NeuralNetwork::SPtr n, bool training_phase=true) const { return loss_function_eval(*n, training_phase);  }
	Scalar validation_function_eval(NeuralNetwork::SPtr n, bool training_phase=true) const { return validation_function_eval(*n, training_phase);  }
	Scalar test_function_eval(NeuralNetwork::SPtr n, bool training_phase=true) const { return test_function_eval(*n, training_phase);  }
	
	const NeuralNetwork::SPtr current_best_network() const { return best.network; }
	const Scalar current_best_eval() const { return best.eval; }

	bool loss_function_compare(Scalar left, Scalar right) const;
	bool validation_function_compare(Scalar left, Scalar right) const;
	bool test_function_compare(Scalar left, Scalar right) const;

	Evaluation::SPtr loss_function() const;
	Evaluation::SPtr validation_function() const;
	Evaluation::SPtr test_function() const;

	Scalar loss_function_worst() const;
	Scalar validation_function_worst() const;
	Scalar test_function_worst() const;

protected:
	//help
	size_t n_sup_pass() const ;
	size_t n_pass() const ;
    //funcs
	bool init();
    //Denn
    void execute_a_pass(size_t pass, size_t n_sub_pass);
	void execute_a_sub_pass(size_t pass, size_t sub_pass);
	void execute_update_best(bool first=false);
	void execute_pass();
	void execute_pass_sync();
	void execute_pass_seq();
	//coevolution context (seq update)
	size_t context_of(size_t subpop_id) const;
	void   reeval_sub_population(size_t subpop_id);
	//track the changes of the best of a sub population
	struct BestTrack
	{
		size_t            id;
		const Individual* ptr;
		Scalar            eval;
	};
	BestTrack best_track(size_t subpop_id) const;
	void      best_track_update(size_t subpop_id, const BestTrack& before);
	//incremental evaluation
	void   incremental_init();
	size_t incremental_key() const;
	void   incremental_update_cache();
	bool   incremental_enabled(const Individual& ind) const;
	Scalar incremental_eval(Individual& ind) const;
	void   incremental_check(Individual& ind, size_t thread_id, Scalar eval) const;
	//statistics
	void execute_statistics(size_t pass, size_t sub_pass);
	void execute_population_dump(size_t generation) const;
	void execute_restart();
	//load next batch
	void loss_function_eval_all();
	bool next_batch();
    //utils
	void execute_loss_function_on_all_population(Population &population) const;
	//map population
	PopulationDescription one_sub_population();
	PopulationDescription layer_sub_population();
	PopulationDescription matrix_sub_population();
	PopulationDescription neuron_sub_population();
	//build network
	NeuralNetwork::SPtr build_neural() const;
	NeuralNetwork::SPtr build_mean_neural() const;
	void refresh_mean_context();
	NeuralNetwork::SPtr build_neural_network(Individual &i, size_t thread_id = 0) const;
	//all nets
	std::vector<NeuralNetwork::SPtr> build_line_np_neural() const;
	std::vector<NeuralNetwork::SPtr> build_cross_np_neural() const;
	//gen random function
	RandomFunction       gen_random_func() const;
	RandomFunctionThread gen_random_func_thread() const;
	//gen clamp function
	ClampFunction gen_clamp_func() const;
    //parameters
	Parameters m_paramters;
	//Random engine
	Random&	m_main_random;
	mutable RandomList m_population_random;
	//offset of each sub population in the global slots
	std::unordered_map<const SubPopulation*, size_t> m_subpop_offset;
	//a network for each slot (no allocations/locks during the evaluations)
	mutable std::vector<NeuralNetwork::SPtr> m_eval_networks;
	//multi threads
	ThreadPool*	m_thpool;
	mutable std::mutex  m_mutex;
	mutable PromiseList m_promises;
    //Denn
    EvolutionMethodList m_e_methods;
    Population::SPtr m_population;
	ClampFunction m_clamp_function;
	SelectionType::Value m_selection;
	UpdateNetwork::Value m_update;
	//coevolution context: version of the best of each sub population, and for each sub population
	//the context (versions of the bests of the others) used to evaluate its parents
	std::vector<size_t> m_best_version;
	std::vector<size_t> m_context_seen;
	size_t              m_batch_version{0};
	//incremental evaluation: plan of each sub population and cache of the context (network of the bests)
	struct IncrementalPlan
	{
		bool   enabled{ false };
		size_t layer{ 0 };          //the only layer changed by the sub population
		std::vector<int> rows_w;    //units of the layer with changed weights
		std::vector<int> rows_b;    //units of the layer with only the bias changed
	};
	std::unordered_map<const SubPopulation*, IncrementalPlan> m_inc_plans;
	struct IncrementalCache
	{
		size_t key{ size_t(-1) };
		NeuralNetwork::SPtr network;   //the network of the bests
		std::vector<Matrix> outputs;   //output of each layer on the current batch
	}
	m_inc_cache;
	bool m_inc_check{ false };         //debug: compare with the full evaluation
	mutable std::mutex m_inc_check_mutex;
	mutable Scalar m_inc_check_max_err{ 0 };
	mutable Scalar m_inc_check_max_out_err{ 0 };
	mutable Scalar m_inc_check_max_w_err{ 0 };
    //eval
	Evaluation::SPtr m_loss_function;
	Evaluation::SPtr m_validation_function;
	Evaluation::SPtr m_test_function;
	//neural netowrk
	struct 
	{
		BuildNetwork::Value build_type;
		Scalar              eval;
		NeuralNetwork::SPtr network;
	}
	best;
	const NeuralNetwork&  m_start_network;
	//dataset
	DataSetLoader*		  m_dataset_loader;
	TestSetStream         m_dataset_batch;
	//the validation set, read once (n.b. a read from a .gz file decompresses it from the start)
	DataSetScalar         m_validation;
	//number of restarts done (scale of the restart noise = restart_decay ^ m_restart_count)
	size_t                m_restart_count{ 0 };
	//mean build: the mean individual of each sub population (refreshed once per pass)
	std::vector<Individual::SPtr> m_mean_individuals;
    //shell info
	RuntimeOutput::SPtr   m_output;
	//statistics info
	Json m_statistics;
};

} // Denn
