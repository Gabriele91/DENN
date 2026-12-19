#include "Denn/Denn/Mutation.h"
#include "Denn/Denn/Solver.h"
#include <algorithm>
#include <sstream>
#include <iterator>
namespace Denn
{
	class RandOne : public Mutation
	{
	public:

		RandOne(const EvolutionMethod& emethod) : Mutation(emethod) {}

		virtual void operator()
		(
			size_t id_target,
			Individual& output
		) override
		{
			//init generator
			auto& rand_deck = random(id_target).deck();
			//set population size in deck
			rand_deck.reinit(population().size());
			//as in DENN: new random individuals for each matrix of the network
			for(const auto& seg : population().segments())
			{
				rand_deck.reset();
				const size_t o = seg.m_offset, n = seg.m_size;
				const ColArray& x_a = parent(rand_deck.get_random_id(id_target)).array();
				const ColArray& x_b = parent(rand_deck.get_random_id(id_target)).array();
				const ColArray& x_c = parent(rand_deck.get_random_id(id_target)).array();
				output.array().segment(o,n) = (x_a.segment(o,n) + (x_b.segment(o,n) - x_c.segment(o,n)) * output.f()).cwiseMax(solver().clamp_min()).cwiseMin(solver().clamp_max());
			}
		}
	};
	REGISTERED_MUTATION(RandOne, "rand/1")

	class RandTwo : public Mutation
	{
	public:

		RandTwo(const EvolutionMethod& emethod) : Mutation(emethod) {}

		virtual void operator()
		(
			size_t id_target,
			Individual& output
		) override
		{
			//init generator
			auto& rand_deck = random(id_target).deck();
			//set population size in deck
			rand_deck.reinit(population().size());
			//as in DENN: new random individuals for each matrix of the network
			for(const auto& seg : population().segments())
			{
				rand_deck.reset();
				const size_t o = seg.m_offset, n = seg.m_size;
				const ColArray& x_a = parent(rand_deck.get_random_id(id_target)).array();
				const ColArray& x_b = parent(rand_deck.get_random_id(id_target)).array();
				const ColArray& x_c = parent(rand_deck.get_random_id(id_target)).array();
				const ColArray& x_d = parent(rand_deck.get_random_id(id_target)).array();
				const ColArray& x_e = parent(rand_deck.get_random_id(id_target)).array();
				output.array().segment(o,n) = (x_a.segment(o,n) + ((x_b.segment(o,n) - x_c.segment(o,n)) + (x_d.segment(o,n) - x_e.segment(o,n))) * output.f()).cwiseMax(solver().clamp_min()).cwiseMin(solver().clamp_max());
			}
		}
	};
	REGISTERED_MUTATION(RandTwo, "rand/2")
}