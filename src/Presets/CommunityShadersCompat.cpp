#include "CommunityShadersCompat.h"

#include "BaselineManager.h"
#include "Feature.h"
#include "Presets/UnifiedPresetCatalog.h"
#include "Utils/FileSystem.h"
#include "Utils/SettingsCatalog.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <unordered_map>
#include <unordered_set>

using json = nlohmann::json;

namespace CommunityShadersCompat
{
	namespace
	{
		constexpr size_t kMaxTableSize = 256 * 1024;
		constexpr size_t kMaxPackFileSize = 1024 * 1024;
		constexpr size_t kMaxPackFilesScanned = 4000;
		constexpr float kGIDefaultAORadius = 256.0f;
		constexpr float kCascadesDefaultAORadius = 150.0f;
		constexpr float kAuroraDefaultBrightness = 0.75f;
		constexpr float kAuroraDefaultSpeed = 0.6f;

		struct Table
		{
			std::unordered_set<std::string> lumaOnlyFeatures;
			std::unordered_map<std::string, json> parity;
			std::unordered_map<std::string, json> lumaOnlyParity;
			std::unordered_map<std::string, std::vector<std::string>> lumaOnlyPaths;
		};

		struct ScanState
		{
			bool hostDeclared = false;
			bool setsFeatures = false;
			bool lumaMarker = false;
			size_t scanned = 0;
			std::unordered_set<std::string> sceneLayerFeatures;
		};

		void AddPaths(Table& table, const std::string& feature, const json& paths)
		{
			if (!paths.is_array())
				return;
			for (const auto& path : paths) {
				if (path.is_string() && !path.get_ref<const std::string&>().empty())
					table.lumaOnlyPaths[feature].push_back(path.get<std::string>());
			}
		}

		Table Load()
		{
			Table table;
			const auto path = Util::PathHelpers::GetCommunityShaderPath() / "CommunityShadersCompat.json";
			const auto document = Util::FileHelpers::ReadJsonObject(path, "Community Shaders compatibility table", kMaxTableSize);
			if (!document) {
				logger::warn("[CommunityShadersCompat] {} is missing or invalid; Community Shaders presets apply without parity values", Util::PathHelpers::ToUtf8(path));
				return table;
			}
			if (const auto features = document->find("lumaOnlyFeatures"); features != document->end() && features->is_array()) {
				for (const auto& feature : *features) {
					if (feature.is_string())
						table.lumaOnlyFeatures.insert(feature.get<std::string>());
				}
			}
			if (const auto parity = document->find("parity"); parity != document->end() && parity->is_object()) {
				for (const auto& [feature, values] : parity->items()) {
					if (!values.is_object())
						continue;
					table.parity[feature] = values;
					table.lumaOnlyParity[feature] = values;
					for (const auto& [key, value] : values.items())
						table.lumaOnlyPaths[feature].push_back(key);
				}
			}
			if (const auto defaults = document->find("csDefaults"); defaults != document->end() && defaults->is_object()) {
				for (const auto& [feature, values] : defaults->items()) {
					if (values.is_object())
						Util::Settings::MergeSettings(table.parity[feature], values);
				}
			}
			if (const auto exempt = document->find("exempt"); exempt != document->end() && exempt->is_object()) {
				for (const auto& [feature, paths] : exempt->items())
					AddPaths(table, feature, paths);
			}
			return table;
		}

		const Table& GetTable()
		{
			static const Table table = Load();
			return table;
		}

		bool HasPath(const json& values, std::string_view path)
		{
			const json* node = &values;
			size_t start = 0;
			while (start <= path.size()) {
				const size_t end = std::min(path.find('/', start), path.size());
				if (!node->is_object())
					return false;
				const auto found = node->find(std::string(path.substr(start, end - start)));
				if (found == node->end())
					return false;
				node = &*found;
				start = end + 1;
			}
			return true;
		}

		float ReadFloat(const json& values, const char* key, float fallback)
		{
			const auto found = values.find(key);
			if (found == values.end() || !found->is_number())
				return fallback;
			const float value = found->get<float>();
			if (!std::isfinite(value))
				return fallback;
			return value;
		}

		bool ReadBool(const json& values, const char* key, bool fallback)
		{
			const auto found = values.find(key);
			if (found == values.end())
				return fallback;
			if (found->is_boolean())
				return found->get<bool>();
			if (found->is_number())
				return found->get<double>() != 0.0;
			return fallback;
		}

		bool ReadNumber(const json& value, double& out)
		{
			if (value.is_boolean()) {
				out = value.get<bool>() ? 1.0 : 0.0;
				return true;
			}
			if (value.is_number()) {
				out = value.get<double>();
				return true;
			}
			return false;
		}

		bool SameValue(const json& a, const json& b)
		{
			double x = 0.0;
			double y = 0.0;
			if (ReadNumber(a, x) && ReadNumber(b, y))
				return std::abs(x - y) <= 1e-4 * std::max(1.0, std::abs(y));
			if (a.is_array() && b.is_array()) {
				if (a.size() != b.size())
					return false;
				for (size_t index = 0; index < a.size(); ++index) {
					if (!SameValue(a[index], b[index]))
						return false;
				}
				return true;
			}
			return a == b;
		}

		json TranslateScreenSpaceGI(const json& values)
		{
			json result = json::object();
			if (values.contains("Enabled"))
				result["Enabled"] = ReadBool(values, "Enabled", true);
			if (!ReadBool(values, "EnableGI", true))
				result["Strength"] = 0.0f;
			else if (values.contains("GIStrength"))
				result["Strength"] = std::clamp(ReadFloat(values, "GIStrength", 1.0f), 0.0f, 10.0f);
			if (values.contains("AOPower"))
				result["AOPower"] = std::clamp(ReadFloat(values, "AOPower", 1.0f), 0.0f, 6.0f);
			if (values.contains("AORadius"))
				result["AORadius"] = std::clamp(ReadFloat(values, "AORadius", kGIDefaultAORadius) * (kCascadesDefaultAORadius / kGIDefaultAORadius), 16.0f, 1000.0f);
			return result;
		}

		json TranslateRadianceCascades(const json& values)
		{
			json result = json::object();
			if (values.contains("Enabled"))
				result["Enabled"] = ReadBool(values, "Enabled", true);
			if (values.contains("Strength")) {
				const float strength = std::clamp(ReadFloat(values, "Strength", 1.0f), 0.0f, 6.0f);
				result["EnableGI"] = strength > 0.0f;
				if (strength > 0.0f)
					result["GIStrength"] = strength;
			}
			if (values.contains("AOPower"))
				result["AOPower"] = std::clamp(ReadFloat(values, "AOPower", 1.0f), 0.0f, 6.0f);
			if (values.contains("AORadius"))
				result["AORadius"] = std::clamp(ReadFloat(values, "AORadius", kCascadesDefaultAORadius) * (kGIDefaultAORadius / kCascadesDefaultAORadius), 10.0f, 1024.0f);
			return result;
		}

		json TranslateProceduralAurora(const json& values)
		{
			json result = json::object();
			if (!ReadBool(values, "Enabled", true))
				result["auroraIntensity"] = 0.0f;
			else if (values.contains("Brightness"))
				result["auroraIntensity"] = std::clamp(ReadFloat(values, "Brightness", kAuroraDefaultBrightness) / kAuroraDefaultBrightness, 0.0f, 4.0f);
			if (values.contains("Speed"))
				result["auroraSpeed"] = std::clamp(ReadFloat(values, "Speed", kAuroraDefaultSpeed) / kAuroraDefaultSpeed, 0.0f, 4.0f);
			return result;
		}

		json TranslateNightSkyAurora(const json& values)
		{
			json result = json::object();
			if (!ReadBool(values, "enabled", true)) {
				result["Enabled"] = false;
			} else if (values.contains("auroraIntensity")) {
				const float intensity = std::clamp(ReadFloat(values, "auroraIntensity", 1.0f), 0.0f, 4.0f);
				result["Enabled"] = intensity > 0.0f;
				if (intensity > 0.0f)
					result["Brightness"] = std::clamp(intensity * kAuroraDefaultBrightness, 0.0f, 3.0f);
			}
			if (values.contains("auroraSpeed"))
				result["Speed"] = std::clamp(ReadFloat(values, "auroraSpeed", 1.0f) * kAuroraDefaultSpeed, 0.0f, 4.0f);
			return result;
		}

		bool IsEffects11Manifest(const json& manifest)
		{
			const auto type = manifest.find(UnifiedPresetCatalog::kPresetTypeKey);
			if (type == manifest.end() || !type->is_string())
				return false;
			return _stricmp(type->get_ref<const std::string&>().c_str(), UnifiedPresetCatalog::GetPresetTypeName(UnifiedPresetCatalog::PresetType::E11)) == 0;
		}

		bool IsSkippedPackFolder(const std::filesystem::path& name)
		{
			return _wcsicmp(name.c_str(), L"Forms") == 0 || _wcsicmp(name.c_str(), L"LUT") == 0;
		}

		bool ScanFile(const std::filesystem::path& path, bool inBaseline, ScanState& state)
		{
			const auto feature = BaselineManager::ParseBaselineFeatureName(path);
			if (feature.empty())
				return false;
			if (!inBaseline)
				state.sceneLayerFeatures.insert(feature);
			if (state.hostDeclared)
				return false;
			if (IsLumaOnlyFeature(feature)) {
				state.lumaMarker = true;
				return true;
			}
			state.setsFeatures |= Feature::IsFeatureKnown(feature) || GetTranslationTarget(feature).has_value();
			if (!GetTable().lumaOnlyPaths.contains(feature))
				return false;
			const auto values = Util::FileHelpers::ReadJsonObject(path, "preset file", kMaxPackFileSize);
			if (values && HasLumaOnlySettings(feature, *values)) {
				state.lumaMarker = true;
				return true;
			}
			return false;
		}

		bool ScanPackPath(const std::filesystem::path& packPath, ScanState& state)
		{
			std::error_code ec;
			for (auto it = std::filesystem::recursive_directory_iterator(packPath, std::filesystem::directory_options::skip_permission_denied, ec); !ec && it != std::filesystem::recursive_directory_iterator(); it.increment(ec)) {
				if (state.scanned >= kMaxPackFilesScanned)
					return true;
				const auto& path = it->path();
				if (it.depth() == 0 && it->is_directory(ec) && IsSkippedPackFolder(path.filename())) {
					it.disable_recursion_pending();
					continue;
				}
				if (it.depth() == 0 || path.extension() != ".json" || !it->is_regular_file(ec))
					continue;
				++state.scanned;
				const bool inBaseline = it.depth() == 1 && path.parent_path().filename() == UnifiedPresetCatalog::kBaselineSubdir;
				if (ScanFile(path, inBaseline, state))
					return true;
			}
			return false;
		}
	}

	std::optional<Host> ReadHost(const json& manifest)
	{
		const auto found = manifest.find(kHostKey);
		if (found == manifest.end() || !found->is_string())
			return std::nullopt;
		const auto& host = found->get_ref<const std::string&>();
		if (_stricmp(host.c_str(), kCommunityShadersHost) == 0)
			return Host::CommunityShaders;
		return Host::LumaShaders;
	}

	PackScan ScanPack(const std::string& packId)
	{
		PackScan scan;
		const auto packPaths = Util::PathHelpers::GetUnifiedPackPaths(packId);
		std::optional<Host> declared;
		for (const auto& packPath : packPaths) {
			const auto manifest = UnifiedPresetCatalog::ReadPackManifest(packPath);
			declared = ReadHost(manifest);
			if (!declared && IsEffects11Manifest(manifest))
				declared = Host::LumaShaders;
			if (declared)
				break;
		}
		if (declared == Host::LumaShaders)
			return scan;

		ScanState state;
		state.hostDeclared = declared.has_value();
		for (const auto& packPath : packPaths) {
			if (ScanPackPath(packPath, state))
				break;
		}
		if (state.lumaMarker || (!state.hostDeclared && !state.setsFeatures))
			return scan;
		scan.host = Host::CommunityShaders;
		scan.sceneLayerFeatures.assign(state.sceneLayerFeatures.begin(), state.sceneLayerFeatures.end());
		std::ranges::sort(scan.sceneLayerFeatures);
		return scan;
	}

	bool IsLumaOnlyFeature(std::string_view featureShortName)
	{
		return GetTable().lumaOnlyFeatures.contains(std::string(featureShortName));
	}

	bool HasLumaOnlySettings(std::string_view featureShortName, const json& values)
	{
		if (IsLumaOnlyFeature(featureShortName))
			return true;
		const auto& paths = GetTable().lumaOnlyPaths;
		const auto found = paths.find(std::string(featureShortName));
		if (found == paths.end())
			return false;
		for (const auto& path : found->second) {
			if (HasPath(values, path))
				return true;
		}
		return false;
	}

	const json* GetParityValues(std::string_view featureShortName)
	{
		const auto& parity = GetTable().parity;
		const auto found = parity.find(std::string(featureShortName));
		if (found == parity.end())
			return nullptr;
		return &found->second;
	}

	std::optional<std::string_view> GetTranslationTarget(std::string_view communityShadersFeature)
	{
		if (communityShadersFeature == "ScreenSpaceGI")
			return "RadianceCascades";
		if (communityShadersFeature == "ProceduralAurora")
			return "ProceduralNightSky";
		return std::nullopt;
	}

	std::string ResolveFeatureName(std::string_view featureShortName)
	{
		return std::string(GetTranslationTarget(featureShortName).value_or(featureShortName));
	}

	json TranslateFeature(std::string_view communityShadersFeature, const json& values)
	{
		if (!values.is_object())
			return json::object();
		if (communityShadersFeature == "ScreenSpaceGI")
			return TranslateScreenSpaceGI(values);
		if (communityShadersFeature == "ProceduralAurora")
			return TranslateProceduralAurora(values);
		return json::object();
	}

	std::optional<std::string_view> TranslateSettingKey(std::string_view communityShadersFeature, std::string_view key)
	{
		if (communityShadersFeature == "ScreenSpaceGI") {
			if (key == "Enabled" || key == "AOPower" || key == "AORadius")
				return key;
			if (key == "EnableGI" || key == "GIStrength")
				return "Strength";
		}
		if (communityShadersFeature == "ProceduralAurora") {
			if (key == "Enabled" || key == "Brightness")
				return "auroraIntensity";
			if (key == "Speed")
				return "auroraSpeed";
		}
		return std::nullopt;
	}

	std::optional<std::string_view> GetCommunityShadersCounterpart(std::string_view featureShortName)
	{
		if (featureShortName == "RadianceCascades")
			return "ScreenSpaceGI";
		if (featureShortName == "ProceduralNightSky")
			return "ProceduralAurora";
		return std::nullopt;
	}

	json TranslateForCommunityShaders(std::string_view featureShortName, const json& values)
	{
		if (!values.is_object())
			return json::object();
		if (featureShortName == "RadianceCascades")
			return TranslateRadianceCascades(values);
		if (featureShortName == "ProceduralNightSky")
			return TranslateNightSkyAurora(values);
		return json::object();
	}

	std::vector<std::string> ListSettingsCommunityShadersCannotMatch(std::string_view featureShortName, const json& values)
	{
		std::vector<std::string> pointers;
		const auto& parity = GetTable().lumaOnlyParity;
		const auto found = parity.find(std::string(featureShortName));
		if (found == parity.end() || !values.is_object())
			return pointers;
		for (const auto& [key, parityValue] : found->second.items()) {
			const auto value = values.find(key);
			if (value != values.end() && !SameValue(*value, parityValue))
				pointers.push_back("/" + key);
		}
		return pointers;
	}
}
