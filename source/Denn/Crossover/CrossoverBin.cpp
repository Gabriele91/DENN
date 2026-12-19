#include "Denn/Parameters.h"
#include "Denn/Denn/Crossover.h"

namespace Denn
{
	class Bin : public Crossover
	{
	public:
		Bin(const EvolutionMethod& method) : Crossover(method) {}

		virtual void operator()
		(
			  size_t id_target,
				Individual& output
	  ) override
		{
			//elements (n.b. references: array() returns a ColArray&, 'auto' would make a copy)
			const ColArray& w_target = parent(id_target).array();
			ColArray& w_mutant = output.array();
			//as in DENN: one random index for each matrix of the network
			for(const auto& seg : population().segments())
			{
				//random i
				size_t e_rand = seg.m_offset + random(id_target).index_rand(seg.m_size);
				//cross
				for (size_t e = seg.m_offset; e != seg.m_offset + seg.m_size; ++e)
				{
					//!(RandomIndices::random() < cr || e_rand == e)
					if (e_rand != e && output.cr() <= random(id_target).uniform())
					{
						w_mutant(e) = w_target(e);
					}
				}
			}
		}
    };
	REGISTERED_CROSSOVER(Bin,"bin")
}