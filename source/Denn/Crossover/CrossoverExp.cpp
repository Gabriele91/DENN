#include "Denn/Denn/Crossover.h"
#include "Denn/Parameters.h"

namespace Denn
{
	class Exp : public Crossover
	{
	public:
		Exp(const EvolutionMethod& method) : Crossover(method) {}

		virtual void operator()
		(
			size_t id_target,
			Individual& output
		)
		{
			//elements (n.b. references: array() returns a ColArray&, 'auto' would make a copy)
			const ColArray& w_target = parent(id_target).array();
			ColArray& w_mutant = output.array();
			//as in DENN: for each matrix of the network
			for(const auto& seg : population().segments())
			{
				//random i
				size_t e_rand = random(id_target).index_rand(seg.m_size);
				size_t e_start = random(id_target).index_rand(seg.m_size);
				//event
				bool copy_event = false;
				//CROSS
				for (size_t e = 0; e != seg.m_size; ++e)
				{
					//id circ
					size_t e_circ = (e_start + e) % seg.m_size;
					//crossover
					//!(RandomIndices::random() < cr || e_rand == e)
					copy_event |= (e_rand != e_circ && output.cr() <= random(id_target).uniform());
					//copy all vector
					if (copy_event)
					{
						w_mutant(seg.m_offset + e_circ) = w_target(seg.m_offset + e_circ);
					}
				}
			}
		}
	};
	REGISTERED_CROSSOVER(Exp, "exp")
}