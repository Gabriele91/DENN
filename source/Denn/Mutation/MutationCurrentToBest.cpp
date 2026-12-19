#include "Denn/Denn/Mutation.h"
#include "Denn/Denn/Solver.h"
#include <algorithm>
#include <sstream>
#include <iterator>
namespace Denn
{
	class CurrentToBest : public Mutation
	{
	public:

		CurrentToBest(const EvolutionMethod& emethod) : Mutation(emethod) {}

		virtual void operator()		
		(
			size_t id_target,
			Individual& output
		) 
		override
		{
			//deck
			auto& rand_deck = random(id_target).deck();
			//set population size in deck
			rand_deck.reinit(population().size());
			rand_deck.reset();
			//id best
			size_t id_best = population().best_parent_id();
			//alias
			const ColArray& w_target = parent(id_target).array();
			const ColArray& w_best   = parent(id_best).array();
			//as in DENN: new random individuals for each matrix of the network
			for(const auto& seg : population().segments())
			{
				rand_deck.reset();
				const size_t o = seg.m_offset, n = seg.m_size;
				const ColArray& x_a = parent(rand_deck.get_random_id(id_target)).array();
				const ColArray& x_b = parent(rand_deck.get_random_id(id_target)).array();
				output.array().segment(o,n) = ( w_target.segment(o,n) + ((w_best.segment(o,n) - w_target.segment(o,n)) + (x_a.segment(o,n) - x_b.segment(o,n))) * output.f() ).cwiseMax(solver().clamp_min()).cwiseMin(solver().clamp_max());
			}
		}

	};
	REGISTERED_MUTATION(CurrentToBest, "curr_best")

	class CurrentToPBest : public Mutation
	{
	public:

		//required sort
		virtual bool required_sort() const override { return true; }

		CurrentToPBest(const EvolutionMethod& emethod) : Mutation(emethod) 
		{ 
			//Get archive
			if(evolution_method().get_context_data().get_type() == static_variant_type<IndividualList>())
			{
				m_archive = evolution_method().get_context_data().get_ptr<IndividualList>();
			}
			//Get percentage of best individuals
			m_perc_of_best = parameters().m_perc_of_best;
		}

		virtual void operator()		
		(
			size_t id_target,
			Individual& output
		) 
		override
		{		
			//get generator
			auto& rand_deck = random(id_target).deck();
			//set population size in deck
			rand_deck.reinit(current_np());
			rand_deck.reset();
			//best (n.b. sort population from best to worst)
			size_t range_best = size_t(output.p() * Scalar(current_np()));
			size_t id_best    = range_best ? random(id_target).index_rand(range_best) : size_t(0);
			//alias
			const ColArray& w_target = parent(id_target).array();
			const ColArray& w_best   = parent(id_best).array();
			ColArray& w_final = output.array();
			//as in DENN: new random individuals for each matrix of the network
			for(const auto& seg : population().segments())
			{
				//do rand
				rand_deck.reset();
				//a
				const ColArray& x_a = parent(rand_deck.get_random_id(id_target)).array();
				//b from archive (JADE/SHADE) or population
				const ColArray* x_b = nullptr;
				if(m_archive)
				{
					size_t rand_b = random(id_target).index_rand(m_archive->size() + population().size() - 2);
					x_b = rand_b < m_archive->size() 
						? &archive(rand_b).array() 
						: &parent(rand_deck.get_random_id(id_target)).array();
				}
				else 
				{
					x_b = &parent(rand_deck.get_random_id(id_target)).array();
				}
				//mutation
				const size_t o = seg.m_offset, n = seg.m_size;
				w_final.segment(o,n) = 
				( 
					w_target.segment(o,n) 
				+ ((w_best.segment(o,n) - w_target.segment(o,n)) + (x_a.segment(o,n) - x_b->segment(o,n))) * output.f() 
				).cwiseMax(solver().clamp_min()).cwiseMin(solver().clamp_max());
			}
		}

	protected:

		Scalar m_perc_of_best;
		const Individual& archive(size_t i) const { return *(*m_archive)[i]; } 
		const IndividualList* m_archive{ nullptr };

	};
	REGISTERED_MUTATION(CurrentToPBest, "curr_p_best")
}