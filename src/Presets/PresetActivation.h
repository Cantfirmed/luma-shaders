#pragma once

#include "Utils/FileSystem.h"
#include "Utils/Form.h"
#include "Utils/SceneBlend.h"

#include <algorithm>
#include <filesystem>
#include <map>
#include <set>
#include <string>
#include <vector>

// A declared Baseline pack stacks with another pack unless both set the same scene setting or form edit differently.
namespace PresetActivation
{
	using Footprint = std::map<std::string, nlohmann::json>;

	/** @brief A payload path as a case-insensitive key; Unicode names keep their spelling. */
	inline std::string PathKey(const std::filesystem::path& path)
	{
		auto key = Util::PathHelpers::ToUtf8(path);
		std::ranges::replace(key, '\\', '/');
		std::ranges::transform(key, key.begin(), [](unsigned char c) { return static_cast<char>(c < 0x80 ? std::tolower(c) : c); });
		return key;
	}

	/** @brief What a scene file or form edit belongs to: its weather or location folder, its scene folder, or the form edit itself. Empty for any other file. */
	inline std::filesystem::path GetOwner(const std::filesystem::path& relative)
	{
		const auto depth = std::distance(relative.begin(), relative.end());
		if (depth < 2 || relative.extension() != ".json") {
			return {};
		}
		const auto first = PathKey(*relative.begin());
		if (first == "forms") {
			return relative;
		}
		if (first == "interioronly" || first == "timeofday") {
			return *relative.begin();
		}
		if (depth > 2 && (first == "weather" || first == "locations")) {
			return *relative.begin() / *std::next(relative.begin());
		}
		return {};
	}

	/** @brief A form key spelled the way scene discovery keys its context, so equivalent spellings share addresses. */
	inline std::string CanonicalFormKey(const std::string& formKey)
	{
		const auto components = Util::ParseSpid(formKey);
		if (components.localFormId == 0) {
			return formKey;
		}
		// Resolved without SpidToFormId, which logs every miss.
		auto* handler = RE::TESDataHandler::GetSingleton();
		if (const auto* form = handler && !components.pluginName.empty() ? handler->LookupForm(components.localFormId, components.pluginName) : nullptr) {
			return Util::FormIdToSpid(form->GetFormID());
		}
		return Util::FormatSpid(components.localFormId, components.pluginName);
	}

	/** @brief The key of a path inside a pack, with its weather or location folder re-spelled by CanonicalFormKey. */
	inline std::string ContextKey(const std::filesystem::path& relative)
	{
		auto part = relative.begin();
		const auto first = part == relative.end() ? std::string{} : PathKey(*part);
		if ((first != "weather" && first != "locations") || std::next(part) == relative.end()) {
			return PathKey(relative);
		}
		std::filesystem::path result = *part;
		result /= Util::PathHelpers::FromUtf8(CanonicalFormKey(Util::PathHelpers::ToUtf8(*++part)));
		while (++part != relative.end()) {
			result /= *part;
		}
		return PathKey(result);
	}

	/** @brief The feature a scene file sets: its declared name, else the filename's suffix. */
	inline std::string SceneFeatureName(const std::filesystem::path& relative, const nlohmann::json& document)
	{
		if (const auto feature = document.find("_feature"); feature != document.end() && feature->is_string() && !feature->get_ref<const std::string&>().empty()) {
			return feature->get<std::string>();
		}
		const auto stem = Util::PathHelpers::ToUtf8(relative.stem());
		const auto split = stem.rfind('_');
		return split == std::string::npos ? std::string{} : stem.substr(split + 1);
	}

	/// Matches the runtime scene collector's bound, past which a pack file would exhaust the stack.
	constexpr size_t kMaxNesting = 32;

	/** @brief Flattens setting objects; arrays, scalars and state blends stay whole, and the document's own "_" keys are left out. */
	inline void CollectValues(const nlohmann::json& values, const nlohmann::json::json_pointer& prefix, std::map<std::string, nlohmann::json>& result, size_t depth = 0)
	{
		if (!values.is_object() || (depth > 0 && SceneBlend::IsValid(values))) {
			result[prefix.to_string()] = values;
			return;
		}
		if (depth >= kMaxNesting) {
			return;
		}
		for (const auto& [key, value] : values.items()) {
			if (!prefix.empty() || !key.starts_with('_')) {
				CollectValues(value, prefix / key, result, depth + 1);
			}
		}
	}

	/** @brief Adds the settings a scene file or form edit supplies, with their deletion and transition metadata. */
	inline void Describe(const std::filesystem::path& root, const std::filesystem::path& relative, Footprint& result)
	{
		const auto document = Util::FileHelpers::ReadJsonObject(root / relative, "preset contents");
		if (!document) {
			return;
		}
		const auto owner = ContextKey(GetOwner(relative));
		if (owner.starts_with("forms/")) {
			result.try_emplace(owner, *document);
			return;
		}
		const auto feature = SceneFeatureName(relative, *document);
		if (feature.empty()) {
			return;
		}
		const auto metadata = document->value("_metadata", nlohmann::json::object());
		std::map<std::string, nlohmann::json> values;
		CollectValues(*document, nlohmann::json::json_pointer(), values);
		for (const auto& [path, value] : values) {
			nlohmann::json state{ { "value", value }, { "deleted", false }, { "transition", nullptr } };
			for (const auto& [key, field] : { std::pair{ "entryDeletions", "deleted" }, std::pair{ "entryTransitions", "transition" } }) {
				const auto entries = metadata.is_object() ? metadata.find(key) : metadata.end();
				const nlohmann::json::json_pointer pointer(path);
				if (entries != metadata.end() && entries->contains(pointer)) {
					state[field] = entries->at(pointer);
				}
			}
			result.try_emplace(ContextKey(relative.parent_path()) + "/" + feature + path, std::move(state));
		}
		for (const auto* key : { "timeOfDayEnabled", "targetType" }) {
			if (metadata.is_object() && metadata.contains(key)) {
				result.try_emplace(owner + "?" + key, metadata.at(key));
			}
		}
	}

	/** @brief Scene files and form edits at or below a path inside a pack, relative to the pack and in the path order scene discovery reads them. */
	inline std::vector<std::filesystem::path> ListFiles(const std::filesystem::path& root, const std::filesystem::path& below)
	{
		std::vector<std::filesystem::path> files;
		std::error_code ec;
		if (std::filesystem::is_regular_file(root / below, ec)) {
			files.push_back(below);
			return files;
		}
		std::filesystem::recursive_directory_iterator it(root / below, std::filesystem::directory_options::skip_permission_denied, ec);
		for (const std::filesystem::recursive_directory_iterator end; !ec && it != end; it.increment(ec)) {
			std::error_code entryError;
			auto relative = it->path().lexically_relative(root);
			if (it->is_regular_file(entryError) && !GetOwner(relative).empty()) {
				files.push_back(std::move(relative));
			}
		}
		std::ranges::sort(files);
		return files;
	}

	/** @brief A pack's weather and location folders by ContextKey; a form spelled two ways has two. */
	inline std::multimap<std::string, std::filesystem::path> ListContexts(const std::filesystem::path& root)
	{
		std::multimap<std::string, std::filesystem::path> contexts;
		for (const auto* kind : { "Weather", "Locations" }) {
			std::error_code ec;
			std::filesystem::directory_iterator it(root / kind, std::filesystem::directory_options::skip_permission_denied, ec);
			for (const std::filesystem::directory_iterator end; !ec && it != end; it.increment(ec)) {
				const auto relative = kind / it->path().filename();
				contexts.emplace(ContextKey(relative), relative);
			}
		}
		return contexts;
	}

	/** @brief Whether two packs set the same scene setting or form edit differently. Reads only what both of them supply, so the smaller pack belongs first. */
	inline bool Conflicts(const std::filesystem::path& firstRoot, const std::filesystem::path& secondRoot)
	{
		const auto contexts = ListContexts(secondRoot);
		std::map<std::string, Footprint> shared;
		std::set<std::string> seen;
		for (const auto& relative : ListFiles(firstRoot, {})) {
			const auto owner = GetOwner(relative);
			const auto [second, added] = shared.try_emplace(ContextKey(owner));
			if (added) {
				std::vector<std::filesystem::path> folders;
				for (auto [context, end] = contexts.equal_range(second->first); context != end; ++context) {
					folders.push_back(context->second);
				}
				if (folders.empty()) {
					folders.push_back(owner);
				}
				for (const auto& folder : folders) {
					for (const auto& file : ListFiles(secondRoot, folder)) {
						Describe(secondRoot, file, second->second);
					}
				}
			}
			if (second->second.empty()) {
				continue;
			}
			Footprint first;
			Describe(firstRoot, relative, first);
			for (const auto& [key, value] : first) {
				if (const auto other = second->second.find(key); seen.insert(key).second && other != second->second.end() && other->second != value) {
					return true;
				}
			}
		}
		return false;
	}
}
