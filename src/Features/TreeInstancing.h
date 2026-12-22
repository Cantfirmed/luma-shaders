#pragma once

#include "Buffer.h"
#include "State.h"

#include <d3d11_1.h>

#pragma warning(push)
#pragma warning(disable: 4324)

struct TreeInstancing : Feature
{
public:
	virtual inline std::string GetName() override { return "Tree Instancing"; }
	virtual std::string GetDisplayName() override { return T("feature.tree_instancing.name", "Tree Instancing"); }
	virtual inline std::string GetShortName() override { return "TreeInstancing"; }
	virtual std::string_view GetCategory() const override { return FeatureCategories::kLandscapeAndTextures; }

	virtual std::pair<std::string, std::vector<std::string>> GetFeatureSummary() override
	{
		return { T("feature.tree_instancing.description", "Draws trees that share a mesh with one draw call instead of one per tree."),
			{ T("feature.tree_instancing.key_feature_1", "Fewer draw calls in forests, in shadows, the depth prepass and the main pass"),
				T("feature.tree_instancing.key_feature_2", "Every tree keeps its own position, wind and motion vectors"),
				T("feature.tree_instancing.key_feature_3", "Anything that cannot be grouped is drawn as the game draws it") } };
	}

	struct Settings
	{
		bool Enabled = true;
		bool Shadows = true;
		bool LightShadows = true;
		bool AllStatics = true;
		bool DepthPrepass = true;
		bool MainPass = true;
	};

	Settings settings;

	virtual void DrawSettings() override;
	virtual bool HasDebugSection() const override { return true; }
	virtual void DrawDebugSection() override;
	virtual void LoadSettings(json& o_json) override;
	virtual void SaveSettings(json& o_json) override;
	virtual void RestoreDefaultSettings() override;

	virtual void SetupResources() override;
	virtual void Reset() override;
	virtual void ClearShaderCache() override;
	virtual void PostPostLoad() override;

	struct Hooks;

private:
	enum class View : std::uint8_t
	{
		Shadow,
		LightShadow,
		Depth,
		World,
		Count
	};
	static constexpr std::size_t kViewCount = static_cast<std::size_t>(View::Count);

	static constexpr std::uint32_t kNone = ~0u;
	static constexpr std::size_t kKeyWords = 16;
	static constexpr std::size_t kTableSize = 8192;
	static constexpr std::size_t kSkipSize = 1024;
	static constexpr std::size_t kRepeatSize = 4096;
	static constexpr std::size_t kWindCacheSize = 8192;
	static constexpr std::uint32_t kWindowRows = 4096;
	static constexpr std::uint32_t kRingRows = kWindowRows * 16;

	using Row = std::array<float, 4>;
	using Key = std::array<std::uint64_t, kKeyWords>;

	struct EntryState
	{
		std::uint32_t alphaTestEnabled = 0;
		std::uint32_t cullMode = 0;
		std::uint32_t fillMode = 0;
		std::uint32_t depthBiasMode = 0;
		std::uint32_t depthMode = 0;
		std::uint32_t stencilMode = 0;
		std::uint32_t stencilRef = 0;
		std::uint32_t alphaBlendMode = 0;
		std::uint32_t alphaToCoverage = 0;
		std::uint32_t alphaBlendWriteMode = 0;
	};

	struct Queued
	{
		RE::BSRenderPass* pass = nullptr;
		std::uint32_t next = kNone;
	};

	struct Group
	{
		Key key{};
		EntryState entry;
		std::uint64_t meshHash = 0;
		std::uint32_t technique = 0;
		std::uint32_t renderFlags = 0;
		bool alphaTest = false;
		bool fixed = false;
		std::uint32_t first = kNone;
		std::uint32_t last = kNone;
		std::uint32_t count = 0;
	};

	struct Slot
	{
		std::uint32_t generation = 0;
		std::uint32_t group = 0;
	};

	struct Skip
	{
		std::uint64_t mesh = 0;
		std::uint32_t untilFrame = 0;
	};

	struct Repeat
	{
		std::uint64_t mesh = 0;
		std::uint32_t scope = 0;
		std::uint32_t count = 0;
		std::uint32_t repeatFrame = 0;
		std::uint32_t restFrame = 0;
	};

	struct WindEntry
	{
		const RE::BSLeafAnimNode* node = nullptr;
		std::uint32_t frame = 0;
		std::array<float, 4> inputs{};
		Row row{};
	};

	struct Signature
	{
		State::PermutationCB permutation{};
		std::array<const void*, 16> textures{};
		std::array<std::uint32_t, 16> samplers{};
		std::uint64_t pixelConstants = 0;
		std::uint32_t cullMode = 0;
		std::uint32_t depthMode = 0;
		std::uint32_t alphaBlendMode = 0;
		float alphaTestRef = 0.0f;
		std::int32_t roomIndex = -1;
		std::uint32_t shadowBitMask = 0;
		std::uint32_t firstPerson = 0;
		bool snowSkipped = false;
	};

	struct Member
	{
		RE::BSRenderPass* pass = nullptr;
		float distance = 0.0f;
		std::optional<float> previousTimer;
	};

	struct Active
	{
		const Group* group = nullptr;
		RE::BSRenderPass* pass = nullptr;
		RE::BSGraphics::VertexShader* variant = nullptr;
		ID3D11VertexShader* boundVertexShader = nullptr;
		std::uint32_t rowsPerInstance = 0;
		std::uint32_t drawRowsPerInstance = 0;
		std::uint32_t instances = 0;
		bool geometrySet = false;
		bool ready = false;
		bool drawn = false;
		bool waiting = false;
	};

	struct Intercept
	{
		bool active = false;
		bool vertexMapped = false;
		bool pixelMapped = false;
		ID3D11Resource* vertexBuffer = nullptr;
		ID3D11Resource* pixelBuffer = nullptr;
		std::uint32_t vertexBytes = 0;
		std::uint32_t pixelBytes = 0;
	};

	struct ViewStats
	{
		std::uint32_t queued = 0;
		std::uint32_t draws = 0;
		std::uint32_t instances = 0;
		std::uint32_t single = 0;
		std::uint32_t mismatched = 0;
	};

	bool hooksInstalled = false;
	bool resourcesReady = false;
	std::array<bool, 2> shaderUnavailable{};
	std::array<std::uint32_t, 2> waitingFlushes{};

	std::uint32_t cascadeDepth = 0;
	std::uint32_t lightShadowDepth = 0;
	std::uint32_t depthPassDepth = 0;
	std::uint32_t worldDepth = 0;
	std::uint32_t scopeDepth = 0;
	std::uint32_t persistentDepth = 0;
	View scopeView = View::Shadow;
	bool scopeEnabled = false;
	bool scopeStatics = false;
	DWORD renderThread = 0;
	std::uint32_t frameIndex = 0;

	bool replaying = false;
	std::uint32_t generation = 1;
	std::vector<Queued> queue;
	std::vector<Group> groups;
	std::vector<Slot> table;
	std::vector<Skip> skips;
	std::vector<Repeat> repeats;
	const void* viewSource = nullptr;
	std::uint32_t scopeIndex = 0;
	std::vector<Member> members;
	std::vector<Member> leftovers;
	std::vector<Row> rows;
	std::vector<Row> drawRows;
	std::vector<Signature> signatures;
	std::vector<std::uint8_t> usable;
	std::vector<WindEntry> windCache;

	Active active;
	Intercept intercept;

	alignas(16) std::array<float, 1024> vertexScratch{};
	alignas(16) std::array<float, 1024> pixelScratch{};

	winrt::com_ptr<ID3D11DeviceContext1> context1;
	winrt::com_ptr<ID3D11Buffer> ring;
	std::uint32_t ringRow = 0;

	std::array<ViewStats, kViewCount> frameStats{};
	std::array<ViewStats, kViewCount> lastStats{};

	[[nodiscard]] static bool IsShadowView(View a_view) { return a_view == View::Shadow || a_view == View::LightShadow; }
	[[nodiscard]] static std::size_t KindOf(View a_view) { return a_view == View::World ? 1 : 0; }
	[[nodiscard]] ViewStats& StatsOf(View a_view) { return frameStats[static_cast<std::size_t>(a_view)]; }
	[[nodiscard]] bool InAnyView() const { return (cascadeDepth | lightShadowDepth | depthPassDepth | worldDepth) != 0; }
	[[nodiscard]] std::optional<View> CurrentView() const;
	[[nodiscard]] bool IsViewEnabled(View a_view) const;

	void OnViewEnter(std::uint32_t& a_depth);
	static void OnViewExit(std::uint32_t& a_depth);
	void OnScopeEnter(View a_view, bool a_persistent);
	void OnScopeExit(bool a_persistent);

	bool TryQueue(RE::BSRenderPass* a_pass, std::uint32_t a_technique, bool a_alphaTest, std::uint32_t a_renderFlags);
	[[nodiscard]] std::uint64_t RepeatKey(std::uint64_t a_meshHash) const;
	[[nodiscard]] bool IsRepeated(std::uint64_t a_meshHash);
	void RestShortGroups();
	void SplitGroups();
	void Flush();
	void PrepareChunks();
	bool DrawChunks(ID3D11DeviceContext* a_context, UINT a_indexCount, UINT a_startIndexLocation, INT a_baseVertexLocation);
	void ClearQueue();
	void ReplayGroup(const Group& a_group);
	void ReplayNative(const Group& a_group, RE::BSRenderPass* a_pass);
	void ReplayMember(const Group& a_group, const Member& a_member);

	void SetupUtilityGroup(RE::BSShader* a_shader, std::uint32_t a_renderFlags);
	void SetupLightingGroup(RE::BSShader* a_shader, std::uint32_t a_renderFlags);
	[[nodiscard]] static std::array<Row, 3> PredictWorld(const RE::BSRenderPass* a_pass);
	[[nodiscard]] static std::array<float, 4> ReadWindInputs(const RE::BSLeafAnimNode* a_node);
	[[nodiscard]] const Row* FindWind(const RE::BSRenderPass* a_pass) const;
	void StoreWind(const RE::BSRenderPass* a_pass, const Row& a_row);
	bool PredictUtilityRows(std::size_t a_member);
	void ReadUtilityRows(RE::BSShader* a_shader, std::uint32_t a_renderFlags, bool a_all);
	bool StoreUtilityRows(std::size_t a_member, const RE::BSGraphics::VertexShader* a_vertexShader);
	bool StoreLightingRows(std::size_t a_member, const RE::BSGraphics::VertexShader* a_vertexShader, bool a_projected);
	void CompactRows();
	void BuildDrawRows();
	[[nodiscard]] Signature ReadSignature() const;

	void BeginIntercept(RE::BSGraphics::VertexShader* a_vertexShader, RE::BSGraphics::PixelShader* a_pixelShader);
	void EndIntercept(bool a_upload);
	void UploadHeldRows();
	static void UploadIntercepted(ID3D11Resource* a_buffer, const std::array<float, 1024>& a_scratch, std::uint32_t a_bytes);
	bool OnMap(ID3D11Resource* a_resource, D3D11_MAPPED_SUBRESOURCE* a_mapped);
	[[nodiscard]] bool OnUnmap(ID3D11Resource* a_resource) const;
	bool OnDrawIndexed(ID3D11DeviceContext* a_context, UINT a_indexCount, UINT a_startIndexLocation, INT a_baseVertexLocation);

	[[nodiscard]] static EntryState ReadEntryState();
	static void ApplyEntryState(const EntryState& a_state);
};

#pragma warning(pop)
