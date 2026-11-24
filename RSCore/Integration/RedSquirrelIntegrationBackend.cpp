#include "RedSquirrelIntegrationBackend.h"

namespace redsquirrel
{
	const char* BackendFeatureMessage(BackendFeature feature)
	{
		switch (feature)
		{
		case BackendFeature::SimState: return "sim.state";
		case BackendFeature::SimOff: return "sim.off";
		case BackendFeature::AppDirty: return "app.dirty";
		case BackendFeature::ParamGet: return "param.get";
		case BackendFeature::ParamSet: return "param.set";
		case BackendFeature::AxesState: return "axes.state";
		case BackendFeature::DataGet: return "data.get";
		case BackendFeature::ProcessTrace: return "process.trace";
		case BackendFeature::LogTail: break;
		}
		return "log.tail";
	}

	const std::vector<BackendFeature>& AllBackendFeatures()
	{
		static const std::vector<BackendFeature> features = { BackendFeature::SimState, BackendFeature::SimOff, BackendFeature::AppDirty, BackendFeature::ParamGet,
			BackendFeature::ParamSet, BackendFeature::AxesState, BackendFeature::DataGet, BackendFeature::ProcessTrace, BackendFeature::LogTail };
		return features;
	}

	std::string NotAvailableText(BackendFeature feature)
	{
		return (std::string(BackendFeatureMessage(feature)) + " is not available yet");
	}
}
