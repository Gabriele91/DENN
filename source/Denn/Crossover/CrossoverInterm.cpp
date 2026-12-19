#include "Denn/Denn/Crossover.h"
#include "Denn/Parameters.h"

namespace Denn
{
	class Interm : public Crossover
	{
	public:
		Interm(const EvolutionMethod& method) : Crossover(method) {}

		virtual void operator()
		(
			size_t id_target,
			Individual& output
		)
		{
			//n.b. references: array() returns a ColArray&, 'auto' would make a copy
			const ColArray& w_target = parent(id_target).array();
			ColArray& w_mutant = output.array();
			//random factors in [0,1), one for each weight (a buffer for each thread)
			static thread_local ColArray factors;
			if (factors.size() != w_target.size())
			{
				factors.resize(w_target.size());
			}
			random(id_target).uniform01(factors.data(), size_t(factors.size()));
			//CROSS
			w_mutant = w_target + factors * (w_mutant - w_target);
		}
	};
	REGISTERED_CROSSOVER(Interm, "interm")

	class Interm2 : public Crossover
	{
	public:
		Interm2(const EvolutionMethod& method) : Crossover(method) {}

		virtual void operator()
		(
			size_t id_target,
			Individual& output
		)
		{
			//n.b. references: array() returns a ColArray&, 'auto' would make a copy
			const ColArray& w_target = parent(id_target).array();
			ColArray& w_mutant = output.array();
			//CROSS
			for (decltype(w_target.size()) e = 0; e != w_target.size(); ++e)
			{
				w_mutant(e) = (Scalar(1)-output.cr()) * w_target(e) + output.cr() * w_mutant(e);
			}
		}
	};
	REGISTERED_CROSSOVER(Interm2, "interm2")

}
