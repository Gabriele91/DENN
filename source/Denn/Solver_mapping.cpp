#include "Denn/Parameters.h"
#include "Denn/Denn/Solver.h"

namespace Denn
{
	/////////////////////////////////////////////////
	//map population
	PopulationDescription Solver::one_sub_population()
	{
		size_t np = 0;
		IndividualMap imap;
		PopulationDescription desc;
        for(size_t l = 0; l < m_start_network.size(); ++l)
		{
			for(size_t m = 0; m < m_start_network[l].size(); ++m)
			{
				imap.push(IndividualMap::IndexPair{l,m});
				np += m_start_network[l][m].rows();
			}
		}
		if(*parameters().m_np_perc > Scalar(0))
			np = np * (*parameters().m_np_perc);
		else
			np =  *parameters().m_np;		
		desc.push_back(SubPopulationDescription{ np, imap });
		return desc;
	}
	PopulationDescription Solver::layer_sub_population()
	{
		PopulationDescription desc;
        for(size_t l = 0; l < m_start_network.size(); ++l)
			if(m_start_network[l].size())
			{
				size_t np = 0;
				IndividualMap imap;
				for(size_t m = 0; m < m_start_network[l].size(); ++m)
				{
					imap.push(IndividualMap::IndexPair{l,m});
					np += m_start_network[l][m].rows();
				}
				if(*parameters().m_np_perc > Scalar(0))
					np = np * (*parameters().m_np_perc);
				else
					np =  *parameters().m_np;
				desc.push_back(SubPopulationDescription{ np, imap });
			}
		return desc;
	}
	PopulationDescription Solver::matrix_sub_population()
	{
		PopulationDescription desc;
        for(size_t l = 0; l < m_start_network.size(); ++l)
        for(size_t m = 0; m < m_start_network[l].size(); ++m)
        {
			size_t np =  *parameters().m_np_perc > Scalar(0)
						? size_t(m_start_network[l][m].rows() * *parameters().m_np_perc) 
						:*parameters().m_np;

			desc.push_back(SubPopulationDescription{ 
				np, 
        		IndividualMap({ 
					IndividualMap::IndexPair{l,m}
				})
			});
		}
		return desc;
		}
	PopulationDescription Solver::neuron_sub_population()
	{
		//a sub population for each neuron: its input weights (a column of W) + its bias.
		//Layers that are not fully connected are split by matrix.
		PopulationDescription desc;
		for(size_t l = 0; l < m_start_network.size(); ++l)
		{
			const Layer& layer = m_start_network[l];
			if(!layer.size()) continue;
			if(layer.name() == "fully_connected" && layer.size() == 2)
			{
				//n.b. W is (in x out) column major: the input weights of the neuron j are contiguous
				const size_t n_in  = layer[0].rows();
				const size_t n_out = layer[0].cols();
				for(size_t j = 0; j < n_out; ++j)
				{
					IndividualMap imap;
					imap.push(IndividualMap::IndexPair{ l, 0, j * n_in, n_in });
					imap.push(IndividualMap::IndexPair{ l, 1, j, 1 });
					size_t np = *parameters().m_np_perc > Scalar(0)
							  ? size_t((n_in + 1) * *parameters().m_np_perc)
							  : size_t(*parameters().m_np);
					desc.push_back(SubPopulationDescription{ np, imap });
				}
			}
			else
			{
				for(size_t m = 0; m < layer.size(); ++m)
				{
					size_t np = *parameters().m_np_perc > Scalar(0)
							  ? size_t(layer[m].size() * *parameters().m_np_perc)
							  : size_t(*parameters().m_np);
					desc.push_back(SubPopulationDescription{ np, IndividualMap({ IndividualMap::IndexPair{l,m} }) });
				}
			}
		}
		return desc;
	}
}