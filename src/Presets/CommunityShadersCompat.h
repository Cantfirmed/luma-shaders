#pragma once

#include <cstdint>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace CommunityShadersCompat
{
	enum class Host : std::uint8_t
	{
		LumaShaders,
		CommunityShaders
	};

	struct PackScan
	{
		Host host = Host::LumaShaders;
		std::vector<std::string> sceneLayerFeatures;
	};

	inline constexpr const char* kHostKey = "host";
	inline constexpr const char* kLumaShadersHost = "LumaShaders";
	inline constexpr const char* kCommunityShadersHost = "CommunityShaders";

	std::optional<Host> ReadHost(const nlohmann::json& manifest);
	PackScan ScanPack(const std::string& packId);
	bool IsLumaOnlyFeature(std::string_view featureShortName);
	bool HasLumaOnlySettings(std::string_view featureShortName, const nlohmann::json& values);
	const nlohmann::json* GetParityValues(std::string_view featureShortName);
	std::optional<std::string_view> GetTranslationTarget(std::string_view communityShadersFeature);
	std::string ResolveFeatureName(std::string_view featureShortName);
	nlohmann::json TranslateFeature(std::string_view communityShadersFeature, const nlohmann::json& values);
	std::optional<std::string_view> TranslateSettingKey(std::string_view communityShadersFeature, std::string_view key);
	std::optional<std::string_view> GetCommunityShadersCounterpart(std::string_view featureShortName);
	nlohmann::json TranslateForCommunityShaders(std::string_view featureShortName, const nlohmann::json& values);
	std::vector<std::string> ListSettingsCommunityShadersCannotMatch(std::string_view featureShortName, const nlohmann::json& values);
}
