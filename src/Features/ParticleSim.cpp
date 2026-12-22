#include "ParticleSim.h"

#include "Deferred.h"
#include "Features/CloudShadows.h"
#include "Features/Effects11.h"
#include "Features/ExponentialHeightFog.h"
#include "Features/IBL.h"
#include "Features/InteriorSun.h"
#include "Features/LightLimitFix.h"
#include "Features/PhysicalSky.h"
#include "Features/Skylighting.h"
#include "Features/SnowCover.h"
#include "Features/TerrainBlending.h"
#include "Features/TerrainShadows.h"
#include "Features/VolumetricShadows.h"
#include "Features/WetnessEffects.h"
#include "Globals.h"
#include "ShaderCache.h"
#include "State.h"
#include "Utils/D3D.h"
#include "Utils/Game.h"
#include "Utils/UI.h"

#define I18N_KEY_PREFIX "feature.particle_sim."

NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(
	ParticleSim::Settings,
	Enabled,
	BirdIntensity,
	DustMoteIntensity,
	FireflyIntensity,
	FireflyBrightness,
	FirefliesWarmMonthsOnly,
	PollenIntensity,
	SeedPuffIntensity,
	AmbientDistance)

namespace
{
	constexpr uint32_t kMaxLeaves = 4096;
	constexpr uint32_t kMaxSeedPuffs = 12288;
	constexpr uint32_t kMaxParticles = kMaxLeaves + kMaxSeedPuffs;
	constexpr uint32_t kMaxEventsPerFrame = 32;
	constexpr float kMaxDeltaTime = 0.1f;
	constexpr float kTeleportDistance = 4096.0f;
	constexpr float kBirdLifetime = 48.0f;
	constexpr float kMoteLifetime = 18.0f;
	constexpr float kFireflyLifetime = 18.0f;
	constexpr float kPollenLifetime = 14.0f;
	constexpr float kBirdFlocksPerSecond = 1.0f / 30.0f;
	constexpr float kMoteProbesPerSecond = 6.0f;
	constexpr uint32_t kMoteCluster = 20;
	constexpr float kMoteNear = 60.0f;
	constexpr float kMoteFar = 500.0f;
	constexpr float kMoteHover = 260.0f;
	constexpr float kFireflyProbesPerSecond = 8.0f;
	constexpr uint32_t kMaxFireflyPerFrame = 2;
	constexpr float kFireflyCluster = 4.0f;
	constexpr uint32_t kMaxFireflyCluster = 8;
	constexpr float kFireflyNear = 120.0f;
	constexpr float kFireflyFar = 900.0f;
	constexpr float kFireflyHover = 110.0f;
	constexpr float kPollenProbesPerSecond = 10.0f;
	constexpr uint32_t kMaxPollenCluster = 16;
	constexpr float kPollenHover = 160.0f;
	constexpr float kPollenNear = 40.0f;
	constexpr float kPollenFar = 500.0f;
	constexpr float kSeedPuffLifetime = 40.0f;
	constexpr float kSeedPuffProbesPerSecond = 40.0f;
	constexpr uint32_t kMaxSeedPuffProbesPerFrame = 6;
	constexpr uint32_t kMaxSeedPuffProbesPerFrameCap = 12;
	constexpr float kSeedPuffShare = 0.35f;
	constexpr float kSeedPuffCluster = 10.0f;
	constexpr uint32_t kMaxSeedPuffCluster = 24;
	constexpr float kSeedPuffBurst = 2.0f * kMaxSeedPuffCluster;
	constexpr float kSeedPuffsPerSecond = (kMaxSeedPuffs - kSeedPuffBurst - kMaxSeedPuffCluster) / (kSeedPuffLifetime + 1.0f);
	constexpr float kSeedPuffNear = 80.0f;
	constexpr float kSeedPuffFar = 700.0f;
	constexpr float kSeedPuffHalfAngle = 1.0f;
	constexpr float kMoverMinSpeed = 25.0f;
	constexpr float kNoWater = -1.0e9f;
	constexpr float kLandSlopeProbe = 48.0f;
	constexpr float kMaxLandSlope = 1.2f;
	constexpr float kCellSize = 4096.0f;
	constexpr float kQuadSize = 2048.0f;
	constexpr float kLandVertexSpacing = 128.0f;
	constexpr int kLandGridSize = 17;
	constexpr int kLandLayers = 6;
	constexpr uint32_t kFrameFlagWetness = 1u << 0;
	constexpr uint32_t kFrameFlagSnowCover = 1u << 1;
	constexpr uint32_t kFrameFlagFog = 1u << 2;
	constexpr uint32_t kConstantSlots = 13;
	constexpr uint32_t kCSResourceSlots = 3;
	constexpr uint32_t kPSResourceSlots = 2;
	constexpr uint32_t kPSSamplerSlots = 1;

	struct BSShaderAccumulator_RenderEffects
	{
		static void thunk(RE::BSShaderAccumulator* a_accumulator, uint32_t a_renderFlags)
		{
			globals::features::particleSim.Render(a_accumulator);
			func(a_accumulator, a_renderFlags);
		}
		static inline REL::Relocation<decltype(thunk)> func;
	};

	struct PipelineBackup
	{
		PipelineBackup() = default;
		PipelineBackup(const PipelineBackup&) = delete;
		PipelineBackup& operator=(const PipelineBackup&) = delete;
		~PipelineBackup() { Release(); }

		ID3D11ComputeShader* cs = nullptr;
		ID3D11Buffer* csConstants[kConstantSlots] = {};
		ID3D11ShaderResourceView* csResources[kCSResourceSlots] = {};
		ID3D11UnorderedAccessView* csUAV = nullptr;
		ID3D11SamplerState* csSampler = nullptr;

		ID3D11VertexShader* vs = nullptr;
		ID3D11Buffer* vsConstants[kConstantSlots] = {};
		ID3D11ShaderResourceView* vsResource = nullptr;

		ID3D11PixelShader* ps = nullptr;
		ID3D11Buffer* psConstants[kConstantSlots] = {};
		ID3D11ShaderResourceView* psResources[kPSResourceSlots] = {};
		ID3D11SamplerState* psSamplers[kPSSamplerSlots] = {};

		ID3D11InputLayout* inputLayout = nullptr;
		D3D11_PRIMITIVE_TOPOLOGY topology = D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;

		ID3D11RasterizerState* rasterizer = nullptr;
		UINT viewportCount = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;
		D3D11_VIEWPORT viewports[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE] = {};

		ID3D11RenderTargetView* renderTargets[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT] = {};
		ID3D11DepthStencilView* depthStencil = nullptr;
		ID3D11BlendState* blend = nullptr;
		FLOAT blendFactor[4] = {};
		UINT sampleMask = 0;
		ID3D11DepthStencilState* depthState = nullptr;
		UINT stencilRef = 0;

		void Save(ID3D11DeviceContext* a_context)
		{
			a_context->CSGetShader(&cs, nullptr, nullptr);
			a_context->CSGetConstantBuffers(0, kConstantSlots, csConstants);
			a_context->CSGetShaderResources(0, kCSResourceSlots, csResources);
			a_context->CSGetUnorderedAccessViews(0, 1, &csUAV);
			a_context->CSGetSamplers(0, 1, &csSampler);

			a_context->VSGetShader(&vs, nullptr, nullptr);
			a_context->VSGetConstantBuffers(0, kConstantSlots, vsConstants);
			a_context->VSGetShaderResources(0, 1, &vsResource);

			a_context->PSGetShader(&ps, nullptr, nullptr);
			a_context->PSGetConstantBuffers(0, kConstantSlots, psConstants);
			a_context->PSGetShaderResources(0, kPSResourceSlots, psResources);
			a_context->PSGetSamplers(0, kPSSamplerSlots, psSamplers);

			a_context->IAGetInputLayout(&inputLayout);
			a_context->IAGetPrimitiveTopology(&topology);

			a_context->RSGetState(&rasterizer);
			viewportCount = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;
			a_context->RSGetViewports(&viewportCount, viewports);

			a_context->OMGetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, renderTargets, &depthStencil);
			a_context->OMGetBlendState(&blend, blendFactor, &sampleMask);
			a_context->OMGetDepthStencilState(&depthState, &stencilRef);
		}

		void Restore(ID3D11DeviceContext* a_context)
		{
			a_context->OMSetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, renderTargets, depthStencil);
			a_context->OMSetBlendState(blend, blendFactor, sampleMask);
			a_context->OMSetDepthStencilState(depthState, stencilRef);

			a_context->CSSetShader(cs, nullptr, 0);
			a_context->CSSetConstantBuffers(0, kConstantSlots, csConstants);
			a_context->CSSetShaderResources(0, kCSResourceSlots, csResources);
			a_context->CSSetUnorderedAccessViews(0, 1, &csUAV, nullptr);
			a_context->CSSetSamplers(0, 1, &csSampler);

			a_context->VSSetShader(vs, nullptr, 0);
			a_context->VSSetConstantBuffers(0, kConstantSlots, vsConstants);
			a_context->VSSetShaderResources(0, 1, &vsResource);

			a_context->PSSetShader(ps, nullptr, 0);
			a_context->PSSetConstantBuffers(0, kConstantSlots, psConstants);
			a_context->PSSetShaderResources(0, kPSResourceSlots, psResources);
			a_context->PSSetSamplers(0, kPSSamplerSlots, psSamplers);

			a_context->IASetInputLayout(inputLayout);
			a_context->IASetPrimitiveTopology(topology);

			a_context->RSSetState(rasterizer);
			a_context->RSSetViewports(viewportCount, viewports);

			Release();
		}

		void Release()
		{
			auto release = [](auto*& a_pointer) {
				if (a_pointer) {
					a_pointer->Release();
					a_pointer = nullptr;
				}
			};
			release(cs);
			for (auto& buffer : csConstants)
				release(buffer);
			for (auto& view : csResources)
				release(view);
			release(csUAV);
			release(csSampler);
			release(vs);
			for (auto& buffer : vsConstants)
				release(buffer);
			release(vsResource);
			release(ps);
			for (auto& buffer : psConstants)
				release(buffer);
			for (auto& view : psResources)
				release(view);
			for (auto*& sampler : psSamplers)
				release(sampler);
			release(inputLayout);
			release(rasterizer);
			for (auto& view : renderTargets)
				release(view);
			release(depthStencil);
			release(blend);
			release(depthState);
		}
	};

	float4 ToFloat4(const RE::NiColor& a_color)
	{
		return { a_color.red, a_color.green, a_color.blue, 1.0f };
	}

	float Smoothstep(float a_edge0, float a_edge1, float a_value)
	{
		const float t = std::clamp((a_value - a_edge0) / (a_edge1 - a_edge0), 0.0f, 1.0f);
		return t * t * (3.0f - 2.0f * t);
	}

	float SeasonActivity(uint32_t a_month)
	{
		if (a_month >= 3 && a_month <= 8) {
			return 1.0f;
		}
		if (a_month == 2 || a_month == 9) {
			return 0.5f;
		}
		return 0.0f;
	}

	bool GetLandSlope(RE::TES* a_tes, const RE::NiPoint3& a_position, float2& o_slope)
	{
		float heights[4] = { a_position.z, a_position.z, a_position.z, a_position.z };
		const RE::NiPoint3 probes[4] = { { a_position.x - kLandSlopeProbe, a_position.y, a_position.z }, { a_position.x + kLandSlopeProbe, a_position.y, a_position.z }, { a_position.x, a_position.y - kLandSlopeProbe, a_position.z }, { a_position.x, a_position.y + kLandSlopeProbe, a_position.z } };
		for (int i = 0; i < 4; ++i) {
			if (!a_tes->GetLandHeight(probes[i], heights[i]) || !std::isfinite(heights[i])) {
				return false;
			}
		}
		o_slope = { (heights[1] - heights[0]) / (2.0f * kLandSlopeProbe), (heights[3] - heights[2]) / (2.0f * kLandSlopeProbe) };
		const float slopeLength = std::sqrt(o_slope.x * o_slope.x + o_slope.y * o_slope.y);
		if (slopeLength > kMaxLandSlope) {
			o_slope.x *= kMaxLandSlope / slopeLength;
			o_slope.y *= kMaxLandSlope / slopeLength;
		}
		return true;
	}

	float ClassifyGrassPath(std::string a_path)
	{
		std::transform(a_path.begin(), a_path.end(), a_path.begin(), [](unsigned char a_c) { return static_cast<char>(std::tolower(a_c)); });
		const auto has = [&a_path](std::initializer_list<std::string_view> a_keys) { return std::any_of(a_keys.begin(), a_keys.end(), [&a_path](std::string_view a_key) { return a_path.find(a_key) != std::string::npos; }); };
		const bool rocky = has({ "rock", "stone", "gravel", "cliff", "boulder", "pebble" });
		if (has({ "snow", "glacier", "frost" }) || has({ "road", "cobble", "street", "paving", "brick", "tile" }) || has({ "moss" })) {
			return 0.0f;
		}
		if (has({ "grass", "meadow", "hay" })) {
			return rocky ? 0.5f : 1.0f;
		}
		if (has({ "tundra", "field", "plain", "farm", "steppe" })) {
			return rocky ? 0.4f : 0.8f;
		}
		return 0.0f;
	}
}

void ParticleSim::SetupResources()
{
	auto device = globals::d3d::device;

	particleBuffer = eastl::make_unique<Buffer>(StructuredBufferDesc<Particle>(kMaxParticles, true, false), nullptr, "ParticleSim::Particles");
	{
		D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc{};
		srvDesc.Format = DXGI_FORMAT_UNKNOWN;
		srvDesc.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
		srvDesc.Buffer.FirstElement = 0;
		srvDesc.Buffer.NumElements = kMaxParticles;
		particleBuffer->CreateSRV(srvDesc);

		D3D11_UNORDERED_ACCESS_VIEW_DESC uavDesc{};
		uavDesc.Format = DXGI_FORMAT_UNKNOWN;
		uavDesc.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
		uavDesc.Buffer.FirstElement = 0;
		uavDesc.Buffer.NumElements = kMaxParticles;
		particleBuffer->CreateUAV(uavDesc);
	}

	eventBuffer = eastl::make_unique<Buffer>(StructuredBufferDesc<SpawnEvent>(kMaxEventsPerFrame, false, true), nullptr, "ParticleSim::Events");
	{
		D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc{};
		srvDesc.Format = DXGI_FORMAT_UNKNOWN;
		srvDesc.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
		srvDesc.Buffer.FirstElement = 0;
		srvDesc.Buffer.NumElements = kMaxEventsPerFrame;
		eventBuffer->CreateSRV(srvDesc);
	}

	frameConstants = eastl::make_unique<ConstantBuffer>(ConstantBufferDesc<FrameData>(), "ParticleSim::FrameData");

	{
		D3D11_SAMPLER_DESC samplerDesc{};
		samplerDesc.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
		samplerDesc.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
		samplerDesc.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
		samplerDesc.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
		samplerDesc.MaxLOD = D3D11_FLOAT32_MAX;
		DX::ThrowIfFailed(device->CreateSamplerState(&samplerDesc, linearSampler.put()));
		Util::SetResourceName(linearSampler.get(), "ParticleSim::LinearSampler");
	}

	{
		D3D11_BLEND_DESC blendDesc{};
		auto& target = blendDesc.RenderTarget[0];
		target.BlendEnable = TRUE;
		target.SrcBlend = D3D11_BLEND_ONE;
		target.DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
		target.BlendOp = D3D11_BLEND_OP_ADD;
		target.SrcBlendAlpha = D3D11_BLEND_ZERO;
		target.DestBlendAlpha = D3D11_BLEND_ONE;
		target.BlendOpAlpha = D3D11_BLEND_OP_ADD;
		target.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_RED | D3D11_COLOR_WRITE_ENABLE_GREEN | D3D11_COLOR_WRITE_ENABLE_BLUE;
		DX::ThrowIfFailed(device->CreateBlendState(&blendDesc, blendState.put()));
		Util::SetResourceName(blendState.get(), "ParticleSim::BlendState");
	}

	{
		D3D11_RASTERIZER_DESC rasterizerDesc{};
		rasterizerDesc.FillMode = D3D11_FILL_SOLID;
		rasterizerDesc.CullMode = D3D11_CULL_NONE;
		rasterizerDesc.DepthClipEnable = TRUE;
		DX::ThrowIfFailed(device->CreateRasterizerState(&rasterizerDesc, rasterizerState.put()));
		Util::SetResourceName(rasterizerState.get(), "ParticleSim::RasterizerState");
	}

	{
		D3D11_DEPTH_STENCIL_DESC depthDesc{};
		depthDesc.DepthEnable = FALSE;
		depthDesc.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
		depthDesc.DepthFunc = D3D11_COMPARISON_ALWAYS;
		DX::ThrowIfFailed(device->CreateDepthStencilState(&depthDesc, depthStencilState.put()));
		Util::SetResourceName(depthStencilState.get(), "ParticleSim::DepthStencilState");
	}

	clearRequested = true;
}

void ParticleSim::ClearShaderCache()
{
	spawnCS = nullptr;
	simulateCS = nullptr;
	particleVS = nullptr;
	particlePS = nullptr;
	shaderCompileFailed = false;
}

ID3D11ComputeShader* ParticleSim::GetSpawnCS()
{
	if (!spawnCS && !shaderCompileFailed) {
		std::vector<std::pair<const char*, const char*>> defines;
		if (globals::features::skylighting.loaded) {
			defines.push_back({ "SKYLIGHTING", nullptr });
		}
		if (globals::features::snowCover.loaded) {
			defines.push_back({ "SNOW_COVER", nullptr });
		}
		spawnCS.attach(static_cast<ID3D11ComputeShader*>(Util::CompileShader(L"Data\\Shaders\\ParticleSim\\SpawnCS.hlsl", defines, "cs_5_0")));
		shaderCompileFailed = !spawnCS;
	}
	return spawnCS.get();
}

ID3D11ComputeShader* ParticleSim::GetSimulateCS()
{
	if (!simulateCS && !shaderCompileFailed) {
		std::vector<std::pair<const char*, const char*>> defines;
		if (globals::features::skylighting.loaded) {
			defines.push_back({ "SKYLIGHTING", nullptr });
		}
		simulateCS.attach(static_cast<ID3D11ComputeShader*>(Util::CompileShader(L"Data\\Shaders\\ParticleSim\\SimulateCS.hlsl", defines, "cs_5_0")));
		shaderCompileFailed = !simulateCS;
	}
	return simulateCS.get();
}

ID3D11VertexShader* ParticleSim::GetParticleVS()
{
	if (!particleVS && !shaderCompileFailed) {
		particleVS.attach(static_cast<ID3D11VertexShader*>(Util::CompileShader(L"Data\\Shaders\\ParticleSim\\ParticleVS.hlsl", {}, "vs_5_0")));
		shaderCompileFailed = !particleVS;
	}
	return particleVS.get();
}

ID3D11PixelShader* ParticleSim::GetParticlePS()
{
	if (!particlePS && !shaderCompileFailed) {
		std::vector<std::pair<const char*, const char*>> defines;
		if (globals::features::skylighting.loaded)
			defines.push_back({ "SKYLIGHTING", nullptr });
		if (globals::features::terrainBlending.loaded)
			defines.push_back({ "TERRAIN_BLENDING", nullptr });
		if (globals::features::effects11.loaded)
			defines.push_back({ "EFFECTS11", nullptr });
		if (globals::features::ibl.loaded)
			defines.push_back({ "IBL", nullptr });
		if (globals::features::exponentialHeightFog.loaded)
			defines.push_back({ "EXP_HEIGHT_FOG", nullptr });
		if (globals::features::lightLimitFix.loaded)
			defines.push_back({ "LIGHT_LIMIT_FIX", nullptr });
		if (globals::features::terrainShadows.loaded)
			defines.push_back({ "TERRAIN_SHADOWS", nullptr });
		if (globals::features::cloudShadows.loaded)
			defines.push_back({ "CLOUD_SHADOWS", nullptr });
		if (globals::features::physicalSky.loaded)
			defines.push_back({ "PHYSICAL_SKY", nullptr });
		if (globals::features::volumetricShadows.loaded)
			defines.push_back({ "VOLUMETRIC_SHADOWS", nullptr });
		particlePS.attach(static_cast<ID3D11PixelShader*>(Util::CompileShader(L"Data\\Shaders\\ParticleSim\\ParticlePS.hlsl", defines, "ps_5_0")));
		shaderCompileFailed = !particlePS;
	}
	return particlePS.get();
}

void ParticleSim::PostPostLoad()
{
	stl::detour_thunk<BSShaderAccumulator_RenderEffects>(REL::RelocationID(99940, 106585));
	logger::info("[ParticleSim] Installed hooks");
}

float ParticleSim::ClassifyGrassTexture(RE::TESLandTexture* a_texture)
{
	auto textureSet = a_texture ? Util::GetSeasonalSwap(a_texture->textureSet) : nullptr;
	if (!textureSet) {
		return 0.0f;
	}
	auto [it, inserted] = grassTextureCache.try_emplace(textureSet, 0.0f);
	if (inserted) {
		const char* path = textureSet->GetTexturePath(RE::BSTextureSet::Texture::kDiffuse);
		if (path && *path) {
			it->second = ClassifyGrassPath(path);
		}
	}
	return it->second;
}

float ParticleSim::GetGrassCover(RE::TESObjectCELL* a_cell, const RE::NiPoint3& a_position)
{
	if (!a_cell || !a_cell->IsExteriorCell()) {
		return 0.0f;
	}
	auto land = a_cell->GetRuntimeData().cellLand;
	const auto* coordinates = a_cell->GetCoordinates();
	if (!land || !land->loadedData || !coordinates) {
		return 0.0f;
	}

	const float localX = std::clamp(a_position.x - static_cast<float>(coordinates->cellX) * kCellSize, 0.0f, kCellSize - 0.01f);
	const float localY = std::clamp(a_position.y - static_cast<float>(coordinates->cellY) * kCellSize, 0.0f, kCellSize - 0.01f);
	const uint32_t quadX = localX >= kQuadSize ? 1u : 0u;
	const uint32_t quadY = localY >= kQuadSize ? 1u : 0u;
	const uint32_t quad = quadX | (quadY << 1);
	const float gridX = (localX - static_cast<float>(quadX) * kQuadSize) / kLandVertexSpacing;
	const float gridY = (localY - static_cast<float>(quadY) * kQuadSize) / kLandVertexSpacing;
	const int x0 = std::clamp(static_cast<int>(gridX), 0, kLandGridSize - 2);
	const int y0 = std::clamp(static_cast<int>(gridY), 0, kLandGridSize - 2);
	const float fx = std::clamp(gridX - static_cast<float>(x0), 0.0f, 1.0f);
	const float fy = std::clamp(gridY - static_cast<float>(y0), 0.0f, 1.0f);

	const auto& data = *land->loadedData;
	std::array<float, kLandLayers + 1> slotGrass{};
	slotGrass[0] = ClassifyGrassTexture(data.defQuadTextures[quad]);
	bool anyGrass = slotGrass[0] > 0.0f;
	for (int layer = 0; layer < kLandLayers; ++layer) {
		slotGrass[layer + 1] = ClassifyGrassTexture(data.quadTextures[quad][layer]);
		anyGrass = anyGrass || slotGrass[layer + 1] > 0.0f;
	}
	if (!anyGrass) {
		return 0.0f;
	}

	float grass = 0.0f;
	const float cornerWeights[4] = { (1.0f - fx) * (1.0f - fy), fx * (1.0f - fy), (1.0f - fx) * fy, fx * fy };
	for (int corner = 0; corner < 4; ++corner) {
		const int vertex = (y0 + (corner >> 1)) * kLandGridSize + x0 + (corner & 1);
		float layerWeights[kLandLayers] = {};
		float sum = 0.0f;
		for (int layer = 0; layer < kLandLayers; ++layer) {
			if (data.quadTextures[quad][layer]) {
				layerWeights[layer] = static_cast<float>(static_cast<uint8_t>(data.percents[quad][vertex][layer])) / 255.0f;
				sum += layerWeights[layer];
			}
		}
		const float base = std::max(0.0f, 1.0f - sum);
		const float total = base + sum;
		if (total <= 0.0f) {
			continue;
		}
		float cornerGrass = base * slotGrass[0];
		for (int layer = 0; layer < kLandLayers; ++layer) {
			cornerGrass += layerWeights[layer] * slotGrass[layer + 1];
		}
		grass += cornerWeights[corner] * cornerGrass / total;
	}
	return std::clamp(grass, 0.0f, 1.0f);
}

bool ParticleSim::SampleGrass(RE::NiPoint3& a_point, float a_waterLimit, float& o_waterZ, float& o_grass)
{
	auto tes = globals::game::tes;
	float landZ = 0.0f;
	if (!tes->GetLandHeight(a_point, landZ) || !std::isfinite(landZ)) {
		return false;
	}
	auto cell = tes->GetCell(RE::NiPoint3{ a_point.x, a_point.y, landZ });
	if (!cell || !cell->IsExteriorCell()) {
		return false;
	}
	a_point.z = landZ;
	o_waterZ = kNoWater;
	float waterHeight = 0.0f;
	if (cell->GetWaterHeight(a_point, waterHeight) && std::isfinite(waterHeight) && waterHeight > landZ - 400.0f) {
		o_waterZ = waterHeight;
	}
	if (o_waterZ > landZ + a_waterLimit) {
		return false;
	}
	o_grass = GetGrassCover(cell, a_point);
	return o_grass > 0.0f;
}

bool ParticleSim::ProbeGrass(const RE::NiPoint3& a_cameraPosition, float a_near, float a_far, bool a_sqrtReach, float a_waterLimit, RE::NiPoint3& o_point, float& o_waterZ, float2& o_slope, float& o_grass)
{
	auto tes = globals::game::tes;
	auto camera = RE::Main::WorldRootCamera();
	if (!tes || !camera) {
		return false;
	}
	auto random = [this]() {
		eventSeed = eventSeed * 1664525u + 1013904223u;
		return static_cast<float>((eventSeed >> 8) & 0xFFFFu) / 65535.0f;
	};
	const auto& rotate = camera->world.rotate;
	const float cameraYaw = std::atan2(rotate.entry[1][0], rotate.entry[0][0]);
	float angle = random() * 6.2831853f;
	if (random() < 0.75f) {
		angle = cameraYaw + (random() * 2.0f - 1.0f) * 1.2f;
	}
	float reach = random();
	if (a_sqrtReach) {
		reach = std::sqrt(reach);
	}
	const float distance = a_near + (a_far - a_near) * reach;
	o_point = { a_cameraPosition.x + std::cos(angle) * distance, a_cameraPosition.y + std::sin(angle) * distance, a_cameraPosition.z };

	if (!SampleGrass(o_point, a_waterLimit, o_waterZ, o_grass)) {
		return false;
	}
	return GetLandSlope(tes, o_point, o_slope);
}

uint32_t ParticleSim::ReserveLeafSlots(uint32_t a_count)
{
	if (nextLeafSlot + a_count > kMaxLeaves) {
		nextLeafSlot = 0;
	}
	const uint32_t first = nextLeafSlot;
	nextLeafSlot += a_count;
	return first;
}

uint32_t ParticleSim::ReserveSeedPuffSlots(uint32_t a_count)
{
	if (nextSeedPuffSlot + a_count > kMaxSeedPuffs) {
		nextSeedPuffSlot = 0;
	}
	const uint32_t first = kMaxLeaves + nextSeedPuffSlot;
	nextSeedPuffSlot += a_count;
	return first;
}

uint32_t ParticleSim::GetParticleRange() const
{
	return simulationTime < seedPuffsUntil ? kMaxParticles : kMaxLeaves;
}

bool ParticleSim::IsWildlifeWorld()
{
	static constexpr std::array<std::string_view, 18> kLifelessWords{ "apocrypha", "soulcairn", "soul cairn", "boneyard", "oblivion", "deadlands", "coldharbo", "sovngarde", "aetherius", "nightmare", "pocket", "dimension", "quagmire", "moonshadow", "evergloam", "ashpit", "burning wasteland", "underworld" };
	auto player = globals::game::player;
	const RE::TESWorldSpace* world = player ? player->GetWorldspace() : nullptr;
	if (world == wildlifeWorld)
		return wildlifeAllowed;
	wildlifeWorld = world;
	wildlifeAllowed = true;

	for (int depth = 0; world && depth < 4; ++depth, world = world->parentWorld) {
		if (world->flags.any(RE::TESWorldSpace::Flag::kNoSky)) {
			wildlifeAllowed = false;
			break;
		}
		std::string names = std::string(world->editorID.c_str() ? world->editorID.c_str() : "") + '|' + (world->GetFullName() ? world->GetFullName() : "");
		std::transform(names.begin(), names.end(), names.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
		if (std::any_of(kLifelessWords.begin(), kLifelessWords.end(), [&](std::string_view a_word) { return names.find(a_word) != std::string::npos; })) {
			wildlifeAllowed = false;
			break;
		}
	}
	return wildlifeAllowed;
}

float ParticleSim::GetBirdActivity()
{
	auto calendar = RE::Calendar::GetSingleton();
	if (settings.BirdIntensity <= 0.0f || !globals::game::tes || !calendar || Util::IsInterior() || !IsWildlifeWorld())
		return 0.0f;

	const float hour = calendar->GetHour();
	const uint32_t month = calendar->GetMonth();
	const float season = (month >= 3 && month <= 8) ? 1.0f : ((month == 2 || month == 9) ? 0.5f : 0.0f);
	const float dusk = std::max(1.0f - Smoothstep(0.0f, 1.5f, std::abs(hour - 6.5f)), 1.0f - Smoothstep(0.0f, 1.5f, std::abs(hour - 19.5f)));
	auto sky = globals::game::sky;
	const float windStrength = sky ? std::clamp(sky->windSpeed, 0.0f, 1.0f) : 0.0f;
	const bool precipitation = sky && sky->currentWeather && sky->currentWeather->data.flags.any(RE::TESWeather::WeatherDataFlag::kRainy, RE::TESWeather::WeatherDataFlag::kSnow);
	return precipitation ? 0.0f : Smoothstep(5.0f, 6.5f, hour) * (1.0f - Smoothstep(19.5f, 21.0f, hour)) * (0.6f + 0.4f * dusk) * (0.5f + 0.5f * season) * (1.0f - Smoothstep(0.8f, 1.0f, windStrength));
}

void ParticleSim::BuildBirdEvents(const RE::NiPoint3& a_cameraPosition, float a_deltaTime)
{
	auto tes = globals::game::tes;
	auto camera = RE::Main::WorldRootCamera();
	const float activity = GetBirdActivity();
	if (activity <= 0.0f || !tes || !camera) {
		birdBudget = 0.0f;
		return;
	}
	if (a_deltaTime <= 0.0f)
		return;
	birdBudget = std::min(birdBudget + kBirdFlocksPerSecond * settings.BirdIntensity * activity * a_deltaTime, 1.0f);
	if (birdBudget < 1.0f || frameEvents.size() >= kMaxEventsPerFrame)
		return;
	birdBudget -= 1.0f;

	auto random = [this]() {
		eventSeed = eventSeed * 1664525u + 1013904223u;
		return static_cast<float>((eventSeed >> 8) & 0xFFFFu) / 65535.0f;
	};
	const auto& rotate = camera->world.rotate;
	const float cameraYaw = std::atan2(rotate.entry[1][0], rotate.entry[0][0]);
	const bool circling = random() < 0.4f;
	const float angle = random() < 0.7f ? cameraYaw + (random() * 2.0f - 1.0f) : random() * 6.2831853f;
	const float distance = circling ? 1800.0f + 2400.0f * random() : 3500.0f + 2500.0f * random();
	const RE::NiPoint3 toward{ std::cos(angle), std::sin(angle), 0.0f };
	RE::NiPoint3 point = a_cameraPosition + toward * distance;
	float landZ = a_cameraPosition.z;
	if (!tes->GetLandHeight(point, landZ) || !std::isfinite(landZ))
		landZ = a_cameraPosition.z;
	point.z = std::max(landZ, a_cameraPosition.z) + 900.0f + 1500.0f * random();

	float heading = random() * 6.2831853f;
	if (!circling) {
		const float side = random() < 0.5f ? -1.0f : 1.0f;
		const float lateral = (1500.0f + 2500.0f * random()) * side;
		const RE::NiPoint3 pass{ a_cameraPosition.x - toward.y * lateral, a_cameraPosition.y + toward.x * lateral, 0.0f };
		heading = std::atan2(pass.y - point.y, pass.x - point.x);
	}
	const uint32_t count = circling ? 4 + static_cast<uint32_t>(random() * 8.0f) : 7 + static_cast<uint32_t>(random() * 16.0f);

	eventSeed = eventSeed * 1664525u + 1013904223u;
	SpawnEvent birdEvent{};
	birdEvent.Position = { point.x, point.y, point.z };
	birdEvent.Forward = { std::cos(heading), std::sin(heading) };
	birdEvent.Seed = eventSeed;
	birdEvent.Clearance = circling ? 1.0f : 0.0f;
	birdEvent.LeafSlot = ReserveLeafSlots(count);
	birdEvent.LeafCount = count;
	birdEvent.LeafKind = static_cast<uint32_t>(LeafKind::Bird);
	frameEvents.push_back(birdEvent);
	activeUntil = std::max(activeUntil, simulationTime + kBirdLifetime);
}

void ParticleSim::BuildMoteEvents(const RE::NiPoint3& a_cameraPosition, float a_deltaTime)
{
	auto camera = RE::Main::WorldRootCamera();
	auto calendar = RE::Calendar::GetSingleton();
	auto player = globals::game::player;
	if (settings.DustMoteIntensity <= 0.0f || !camera || !calendar || !player || !Util::IsInterior() || !globals::features::interiorSun.IsActiveInteriorSun()) {
		moteBudget = 0.0f;
		return;
	}
	if (a_deltaTime <= 0.0f)
		return;

	const float hour = calendar->GetHour();
	const float day = Smoothstep(5.5f, 7.5f, hour) * (1.0f - Smoothstep(18.0f, 20.0f, hour));
	moteBudget = day > 0.0f ? std::min(moteBudget + kMoteProbesPerSecond * settings.DustMoteIntensity * day * a_deltaTime, 3.0f) : 0.0f;

	auto random = [this]() {
		eventSeed = eventSeed * 1664525u + 1013904223u;
		return static_cast<float>((eventSeed >> 8) & 0xFFFFu) / 65535.0f;
	};
	const auto& rotate = camera->world.rotate;
	const float cameraYaw = std::atan2(rotate.entry[1][0], rotate.entry[0][0]);
	const float floorZ = player->GetPositionZ();

	for (uint32_t emitted = 0; moteBudget >= 1.0f && emitted < 2 && frameEvents.size() < kMaxEventsPerFrame; ++emitted) {
		moteBudget -= 1.0f;
		const float angle = random() < 0.8f ? cameraYaw + (random() * 2.0f - 1.0f) * 1.0f : random() * 6.2831853f;
		const float distance = kMoteNear + (kMoteFar - kMoteNear) * std::sqrt(random());

		eventSeed = eventSeed * 1664525u + 1013904223u;
		SpawnEvent moteEvent{};
		moteEvent.Position = { a_cameraPosition.x + std::cos(angle) * distance, a_cameraPosition.y + std::sin(angle) * distance, floorZ };
		moteEvent.Forward = { 1.0f, 0.0f };
		moteEvent.Seed = eventSeed;
		moteEvent.Clearance = kMoteHover;
		moteEvent.LeafSlot = ReserveLeafSlots(kMoteCluster);
		moteEvent.LeafCount = kMoteCluster;
		moteEvent.LeafKind = static_cast<uint32_t>(LeafKind::Mote);
		frameEvents.push_back(moteEvent);
		activeUntil = std::max(activeUntil, simulationTime + kMoteLifetime);
	}
}

void ParticleSim::BuildFireflyEvents(const RE::NiPoint3& a_cameraPosition, float a_deltaTime)
{
	auto calendar = RE::Calendar::GetSingleton();
	auto sky = globals::game::sky;
	if (settings.FireflyIntensity <= 0.0f || !globals::game::tes || !calendar || Util::IsInterior() || !IsWildlifeWorld()) {
		fireflyBudget = 0.0f;
		return;
	}
	if (a_deltaTime <= 0.0f) {
		return;
	}

	const float windStrength = sky ? std::clamp(sky->windSpeed, 0.0f, 1.0f) : 0.0f;
	const bool precipitation = sky && sky->currentWeather && sky->currentWeather->data.flags.any(RE::TESWeather::WeatherDataFlag::kRainy, RE::TESWeather::WeatherDataFlag::kSnow);
	const float hour = calendar->GetHour();
	const float night = std::max(Smoothstep(19.5f, 21.0f, hour), 1.0f - Smoothstep(3.5f, 5.0f, hour));
	const float season = settings.FirefliesWarmMonthsOnly ? SeasonActivity(calendar->GetMonth()) : 1.0f;
	const float calm = 1.0f - std::clamp((windStrength - 0.3f) / 0.35f, 0.0f, 1.0f);
	const float activity = precipitation ? 0.0f : night * season * calm;
	if (activity <= 0.0f) {
		fireflyBudget = 0.0f;
		return;
	}

	auto random = [this]() {
		eventSeed = eventSeed * 1664525u + 1013904223u;
		return static_cast<float>((eventSeed >> 8) & 0xFFFFu) / 65535.0f;
	};
	const float farDistance = std::max(settings.AmbientDistance, 200.0f);
	const float nearDistance = std::min(kFireflyNear, farDistance * 0.5f);
	fireflyBudget = std::min(fireflyBudget + kFireflyProbesPerSecond * settings.FireflyIntensity * activity * (farDistance / kFireflyFar) * a_deltaTime, 4.0f);

	uint32_t emitted = 0;
	while (fireflyBudget >= 1.0f && emitted < kMaxFireflyPerFrame && frameEvents.size() < kMaxEventsPerFrame) {
		fireflyBudget -= 1.0f;
		RE::NiPoint3 point;
		float waterZ = kNoWater;
		float2 slope{ 0.0f, 0.0f };
		float grass = 0.0f;
		if (!ProbeGrass(a_cameraPosition, nearDistance, farDistance, false, 150.0f, point, waterZ, slope, grass)) {
			continue;
		}
		const auto count = std::min(kMaxFireflyCluster, static_cast<uint32_t>(std::lround(kFireflyCluster * grass * (0.5f + random()))));
		if (count == 0) {
			continue;
		}

		eventSeed = eventSeed * 1664525u + 1013904223u;
		SpawnEvent fireflyEvent{};
		fireflyEvent.Position = { point.x, point.y, point.z };
		fireflyEvent.Forward = { 1.0f, 0.0f };
		fireflyEvent.Seed = eventSeed;
		fireflyEvent.Clearance = kFireflyHover;
		fireflyEvent.LeafSlot = ReserveLeafSlots(count);
		fireflyEvent.LeafCount = count;
		fireflyEvent.LeafKind = static_cast<uint32_t>(LeafKind::Firefly);
		fireflyEvent.LandSlope = slope;
		fireflyEvent.WaterZ = waterZ;
		frameEvents.push_back(fireflyEvent);
		++emitted;
		activeUntil = std::max(activeUntil, simulationTime + kFireflyLifetime);
	}
}

void ParticleSim::BuildPollenEvents(const RE::NiPoint3& a_cameraPosition, float a_deltaTime)
{
	auto calendar = RE::Calendar::GetSingleton();
	auto sky = globals::game::sky;
	if (settings.PollenIntensity <= 0.0f || !globals::game::tes || !calendar || Util::IsInterior() || !IsWildlifeWorld()) {
		pollenBudget = 0.0f;
		return;
	}
	if (a_deltaTime <= 0.0f) {
		return;
	}

	const float windStrength = sky ? std::clamp(sky->windSpeed, 0.0f, 1.0f) : 0.0f;
	const bool precipitation = sky && sky->currentWeather && sky->currentWeather->data.flags.any(RE::TESWeather::WeatherDataFlag::kRainy, RE::TESWeather::WeatherDataFlag::kSnow);
	const float hour = calendar->GetHour();
	const float day = Smoothstep(6.0f, 8.0f, hour) * (1.0f - Smoothstep(18.0f, 20.0f, hour));
	const float activity = precipitation ? 0.0f : day * SeasonActivity(calendar->GetMonth()) * (1.0f - Smoothstep(0.5f, 0.85f, windStrength));
	if (activity <= 0.0f) {
		pollenBudget = 0.0f;
		return;
	}

	auto random = [this]() {
		eventSeed = eventSeed * 1664525u + 1013904223u;
		return static_cast<float>((eventSeed >> 8) & 0xFFFFu) / 65535.0f;
	};
	const float farDistance = std::min(std::max(settings.AmbientDistance, 200.0f), kPollenFar);
	const float nearDistance = std::min(kPollenNear, farDistance * 0.5f);
	pollenBudget = std::min(pollenBudget + kPollenProbesPerSecond * settings.PollenIntensity * activity * (farDistance / kPollenFar) * a_deltaTime, 4.0f);

	for (uint32_t emitted = 0; pollenBudget >= 1.0f && emitted < 2 && frameEvents.size() < kMaxEventsPerFrame; ++emitted) {
		pollenBudget -= 1.0f;
		RE::NiPoint3 point;
		float waterZ = kNoWater;
		float2 slope{ 0.0f, 0.0f };
		float grass = 0.0f;
		if (!ProbeGrass(a_cameraPosition, nearDistance, farDistance, true, 20.0f, point, waterZ, slope, grass)) {
			continue;
		}
		const auto count = std::min(kMaxPollenCluster, static_cast<uint32_t>(std::lround(10.0f * grass * (0.5f + random()))));
		if (count == 0) {
			continue;
		}

		eventSeed = eventSeed * 1664525u + 1013904223u;
		SpawnEvent pollenEvent{};
		pollenEvent.Position = { point.x, point.y, point.z };
		pollenEvent.Forward = { 1.0f, 0.0f };
		pollenEvent.Seed = eventSeed;
		pollenEvent.Clearance = kPollenHover;
		pollenEvent.LeafSlot = ReserveLeafSlots(count);
		pollenEvent.LeafCount = count;
		pollenEvent.LeafKind = static_cast<uint32_t>(LeafKind::Pollen);
		pollenEvent.LandSlope = slope;
		pollenEvent.WaterZ = waterZ;
		frameEvents.push_back(pollenEvent);
		activeUntil = std::max(activeUntil, simulationTime + kPollenLifetime);
	}
}

float ParticleSim::NextRandom()
{
	eventSeed = eventSeed * 1664525u + 1013904223u;
	return static_cast<float>((eventSeed >> 8) & 0xFFFFu) / 65535.0f;
}

void ParticleSim::BuildSeedPuffEvents(const RE::NiPoint3& a_cameraPosition, float a_deltaTime)
{
	auto tes = globals::game::tes;
	auto camera = RE::Main::WorldRootCamera();
	if (settings.SeedPuffIntensity <= 0.0f || !tes || !camera || Util::IsInterior() || !IsWildlifeWorld()) {
		seedPuffBudget = 0.0f;
		return;
	}
	if (a_deltaTime <= 0.0f) {
		return;
	}

	auto sky = globals::game::sky;
	const float windStrength = sky ? std::clamp(sky->windSpeed, 0.0f, 1.0f) : 0.0f;
	const float windAngle = sky ? sky->windAngle : 0.0f;
	const bool precipitation = sky && sky->currentWeather && sky->currentWeather->data.flags.any(RE::TESWeather::WeatherDataFlag::kRainy, RE::TESWeather::WeatherDataFlag::kSnow);
	const float cluster = kSeedPuffCluster * kSeedPuffShare * settings.SeedPuffIntensity * (0.5f + 0.5f * Smoothstep(0.05f, 0.4f, windStrength));
	if (precipitation || std::lround(cluster * 1.4f) == 0) {
		seedPuffBudget = 0.0f;
		return;
	}

	const auto& rotate = camera->world.rotate;
	const float cameraYaw = std::atan2(rotate.entry[1][0], rotate.entry[0][0]);
	const RE::NiPoint3 windDirection{ std::cos(windAngle), std::sin(windAngle), 0.0f };
	const float farDistance = std::max(settings.AmbientDistance, 200.0f);
	const float nearDistance = std::min(kSeedPuffNear, farDistance * 0.5f);
	const float rangeScale = farDistance / kSeedPuffFar;
	const uint32_t perFrame = std::min(kMaxSeedPuffProbesPerFrameCap, static_cast<uint32_t>(std::ceil(static_cast<float>(kMaxSeedPuffProbesPerFrame) * std::max(rangeScale, 1.0f))));
	seedPuffAllowance = std::min(seedPuffAllowance + kSeedPuffsPerSecond * a_deltaTime, kSeedPuffBurst);
	seedPuffBudget = std::min(seedPuffBudget + kSeedPuffProbesPerSecond * rangeScale * a_deltaTime, static_cast<float>(perFrame) * 1.5f);

	for (uint32_t probe = 0; seedPuffBudget >= 1.0f && probe < perFrame && frameEvents.size() < kMaxEventsPerFrame; ++probe) {
		seedPuffBudget -= 1.0f;
		const float angle = cameraYaw + (NextRandom() * 2.0f - 1.0f) * kSeedPuffHalfAngle;
		const float distance = nearDistance + (farDistance - nearDistance) * NextRandom();
		RE::NiPoint3 point{ a_cameraPosition.x + std::cos(angle) * distance, a_cameraPosition.y + std::sin(angle) * distance, a_cameraPosition.z };
		point -= windDirection * (std::min(distance * 0.3f, 300.0f) * windStrength);
		float waterZ = kNoWater;
		float grass = 0.0f;
		if (!SampleGrass(point, 0.0f, waterZ, grass)) {
			continue;
		}
		const auto count = std::min({ kMaxSeedPuffCluster, static_cast<uint32_t>(seedPuffAllowance), static_cast<uint32_t>(std::lround(cluster * grass * (0.6f + 0.8f * NextRandom()))) });
		if (count == 0) {
			continue;
		}
		float2 slope{ 0.0f, 0.0f };
		if (!GetLandSlope(tes, point, slope)) {
			continue;
		}

		seedPuffAllowance -= static_cast<float>(count);
		eventSeed = eventSeed * 1664525u + 1013904223u;
		SpawnEvent seedPuffEvent{};
		seedPuffEvent.Position = { point.x, point.y, point.z };
		seedPuffEvent.Forward = { windDirection.x, windDirection.y };
		seedPuffEvent.Seed = eventSeed;
		seedPuffEvent.LeafSlot = ReserveSeedPuffSlots(count);
		seedPuffEvent.LeafCount = count;
		seedPuffEvent.LeafKind = static_cast<uint32_t>(LeafKind::SeedPuff);
		seedPuffEvent.LandSlope = slope;
		seedPuffEvent.WaterZ = waterZ;
		frameEvents.push_back(seedPuffEvent);
		seedPuffsUntil = simulationTime + kSeedPuffLifetime + 1.0f;
		activeUntil = std::max(activeUntil, seedPuffsUntil);
	}
}

void ParticleSim::AddMover(RE::Actor* a_actor, const RE::NiPoint3& a_cameraPosition, float a_reach)
{
	if (!a_actor || !a_actor->Is3DLoaded() || a_actor->IsDisabled() || a_cameraPosition.GetSquaredDistance(a_actor->GetPosition()) > a_reach * a_reach) {
		return;
	}
	RE::NiPoint3 velocity;
	a_actor->GetLinearVelocity(velocity);
	const float speedSquared = velocity.x * velocity.x + velocity.y * velocity.y;
	if (!std::isfinite(speedSquared) || !std::isfinite(velocity.z) || speedSquared < kMoverMinSpeed * kMoverMinSpeed) {
		return;
	}
	const float height = a_actor->GetHeight();
	const float scale = std::isfinite(height) && height > 0.0f ? std::clamp(height / 128.0f, 0.35f, 4.0f) : 1.0f;
	movers.push_back({ a_actor->GetPosition(), velocity, 30.0f * scale, 60.0f * scale });
}

void ParticleSim::BuildMovers(const RE::NiPoint3& a_cameraPosition)
{
	movers.clear();
	if (simulationTime >= seedPuffsUntil || Util::IsInterior()) {
		return;
	}

	const float reach = std::max(settings.AmbientDistance, 200.0f);
	AddMover(globals::game::player, a_cameraPosition, reach);
	if (auto processLists = RE::ProcessLists::GetSingleton()) {
		for (auto& handle : processLists->highActorHandles) {
			AddMover(handle.get().get(), a_cameraPosition, reach);
		}
	}
	if (movers.size() > kMaxMovers) {
		std::partial_sort(movers.begin(), movers.begin() + kMaxMovers, movers.end(), [&a_cameraPosition](const Mover& a_left, const Mover& a_right) { return a_cameraPosition.GetSquaredDistance(a_left.Position) < a_cameraPosition.GetSquaredDistance(a_right.Position); });
		movers.resize(kMaxMovers);
	}
}

ParticleSim::FrameData ParticleSim::BuildFrameData(float a_deltaTime, uint32_t a_eventCount) const
{
	FrameData data{};

	if (auto smState = globals::game::smState) {
		if (auto sceneNode = smState->shadowSceneNode[0]) {
			if (auto& fog = sceneNode->GetRuntimeData().fogProperty) {
				const float range = fog->farDistance - fog->nearDistance;
				if (range > 1.0f && std::isfinite(range)) {
					data.FogParams = { fog->nearDistance / range, 1.0f / range, std::max(fog->power, 0.0f), std::clamp(fog->clamp, 0.0f, 1.0f) };
					data.FogNearColor = ToFloat4(fog->nearColor);
					data.FogFarColor = ToFloat4(fog->farColor);
					auto sky = globals::game::sky;
					const bool colorsMissing = data.FogNearColor.x + data.FogNearColor.y + data.FogNearColor.z + data.FogFarColor.x + data.FogFarColor.y + data.FogFarColor.z <= 0.0f;
					if (colorsMissing && sky) {
						data.FogNearColor = ToFloat4(sky->skyColor[RE::TESWeather::ColorTypes::kFogNear]);
						data.FogFarColor = ToFloat4(sky->skyColor[RE::TESWeather::ColorTypes::kFogFar]);
					}
					data.FrameFlags |= kFrameFlagFog;
				}
			}
		}
	}

	auto& snowCover = globals::features::snowCover;
	if (snowCover.loaded && snowCover.IsActive() && snowCover.wsettings.EnableSnowCover && snowCover.views.back()) {
		data.FrameFlags |= kFrameFlagSnowCover;
	}

	auto& wetnessEffects = globals::features::wetnessEffects;
	if (wetnessEffects.loaded && wetnessEffects.settings.EnableWetnessEffects) {
		data.FrameFlags |= kFrameFlagWetness;
	}

	data.MoverCount = static_cast<uint32_t>(movers.size());
	for (size_t i = 0; i < movers.size(); ++i) {
		const auto& mover = movers[i];
		data.Movers[i * 2] = { mover.Position.x, mover.Position.y, mover.Position.z, mover.Radius };
		data.Movers[i * 2 + 1] = { mover.Velocity.x, mover.Velocity.y, mover.Velocity.z, mover.Height };
	}

	data.DeltaTime = a_deltaTime;
	data.EventCount = a_eventCount;
	data.LeafMax = GetParticleRange();
	data.Time = simulationTime;
	data.FireflyBrightness = settings.FireflyBrightness;
	if (auto sky = globals::game::sky; sky && !Util::IsInterior()) {
		const float windStrength = std::clamp(sky->windSpeed, 0.0f, 1.0f);
		const float gust = std::max(0.3f, 0.8f + 0.3f * std::sin(simulationTime * 0.63f) + 0.15f * std::sin(simulationTime * 1.7f + 2.1f));
		data.LeafWind = (100.0f + 300.0f * windStrength) * gust / 60.0f;
		data.Wind = { std::cos(sky->windAngle) * windStrength * 60.0f, std::sin(sky->windAngle) * windStrength * 60.0f };
	}
	return data;
}

void ParticleSim::Render(RE::BSShaderAccumulator* a_accumulator)
{
	if (!loaded || !a_accumulator)
		return;

	if (!settings.Enabled) {
		clearRequested = true;
		hasLastCamera = false;
		return;
	}

	auto state = globals::state;
	if (!state || !state->inWorld || !globals::shaderCache->IsEnabled())
		return;
	if (state->permutationData.ExtraShaderDescriptor & static_cast<uint32_t>(State::ExtraShaderDescriptors::IsReflections))
		return;

	auto smState = globals::game::smState;
	if (a_accumulator->GetRuntimeFlags().firstPerson || !smState || a_accumulator->GetRuntimeData().activeShadowSceneNode != smState->shadowSceneNode[0])
		return;

	if (lastRenderedFrame == state->frameCount)
		return;
	lastRenderedFrame = state->frameCount;

	if (!particleBuffer || !eventBuffer || !frameConstants)
		return;

	const bool paused = globals::game::ui && globals::game::ui->GameIsPaused();
	const float deltaTime = paused ? 0.0f : std::clamp(RE::GetSecondsSinceLastFrame(), 0.0f, kMaxDeltaTime);
	simulationTime += deltaTime;

	const RE::NiPoint3 cameraPosition = Util::GetEyePosition();
	bool clear = clearRequested;
	if (hasLastCamera && cameraPosition.GetDistance(lastCameraPosition) > kTeleportDistance)
		clear = true;
	lastCameraPosition = cameraPosition;
	hasLastCamera = true;

	frameEvents.clear();
	BuildBirdEvents(cameraPosition, deltaTime);
	BuildMoteEvents(cameraPosition, deltaTime);
	BuildFireflyEvents(cameraPosition, deltaTime);
	BuildPollenEvents(cameraPosition, deltaTime);
	BuildSeedPuffEvents(cameraPosition, deltaTime);
	BuildMovers(cameraPosition);

	const bool active = !frameEvents.empty() || simulationTime < activeUntil + 0.5f;
	if (active || clear)
		Dispatch(deltaTime, clear);
}

void ParticleSim::Dispatch(float a_deltaTime, bool a_clear)
{
	auto context = globals::d3d::context;
	auto renderer = globals::game::renderer;
	if (!context || !renderer)
		return;

	auto spawn = GetSpawnCS();
	auto simulate = GetSimulateCS();
	auto vertexShader = GetParticleVS();
	auto pixelShader = GetParticlePS();
	if (!spawn || !simulate || !vertexShader || !pixelShader)
		return;

	auto& runtimeData = renderer->GetRuntimeData();
	auto mainTarget = runtimeData.renderTargets[globals::deferred->forwardRenderTargets[0]];
	auto shadowMask = runtimeData.renderTargets[RE::RENDER_TARGET::kSHADOW_MASK];
	auto sceneDepth = Util::GetCurrentSceneDepthSRV(false);
	if (!mainTarget.RTV || !sceneDepth)
		return;

	const uint32_t eventCount = static_cast<uint32_t>(frameEvents.size());

	PipelineBackup backup;
	backup.Save(context);

	auto profiler = globals::profiler;
	profiler->BeginPass("ParticleSim");

	if (a_clear) {
		const UINT zeros[4] = {};
		context->ClearUnorderedAccessViewUint(particleBuffer->uav.get(), zeros);
		clearRequested = false;
	}

	D3D11_TEXTURE2D_DESC textureDesc{};
	REX::W32::AsReal(mainTarget.texture)->GetDesc(&textureDesc);
	const float2 resolution = Util::ConvertToDynamic(float2{ static_cast<float>(textureDesc.Width), static_cast<float>(textureDesc.Height) });

	auto frameData = BuildFrameData(a_deltaTime, eventCount);
	frameData.RenderHeight = resolution.y;
	frameConstants->Update(frameData);

	if (eventCount > 0) {
		D3D11_MAPPED_SUBRESOURCE mapped{};
		DX::ThrowIfFailed(context->Map(eventBuffer->resource.get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped));
		memcpy_s(mapped.pData, sizeof(SpawnEvent) * kMaxEventsPerFrame, frameEvents.data(), sizeof(SpawnEvent) * eventCount);
		context->Unmap(eventBuffer->resource.get(), 0);
	}

	context->OMSetRenderTargets(0, nullptr, nullptr);

	ID3D11Buffer* frameBuffer = frameConstants->CB();
	ID3D11Buffer* perFrame = *globals::game::perFrame.get();
	ID3D11Buffer* sharedBuffers[2] = { globals::state->sharedDataCB->CB(), globals::state->featureDataCB->CB() };
	ID3D11SamplerState* sampler = linearSampler.get();
	ID3D11UnorderedAccessView* particleUAV = particleBuffer->uav.get();

	context->CSSetConstantBuffers(0, 1, &frameBuffer);
	context->CSSetConstantBuffers(5, 2, sharedBuffers);
	context->CSSetConstantBuffers(12, 1, &perFrame);
	context->CSSetUnorderedAccessViews(0, 1, &particleUAV, nullptr);

	auto& skylighting = globals::features::skylighting;
	if (eventCount > 0) {
		auto& snowCover = globals::features::snowCover;
		ID3D11ShaderResourceView* spawnResources[kCSResourceSlots] = { eventBuffer->srv.get(), snowCover.loaded ? snowCover.views.back().get() : nullptr, skylighting.loaded && skylighting.texProbeArray ? skylighting.texProbeArray->srv.get() : nullptr };
		context->CSSetShaderResources(0, kCSResourceSlots, spawnResources);
		context->CSSetSamplers(0, 1, &sampler);
		context->CSSetShader(spawn, nullptr, 0);
		context->Dispatch(eventCount, 1, 1);
		ID3D11ShaderResourceView* nullResources[kCSResourceSlots] = {};
		context->CSSetShaderResources(0, kCSResourceSlots, nullResources);
	}

	ID3D11ShaderResourceView* zenithOcclusion = skylighting.loaded && skylighting.texZenithOcclusion ? skylighting.texZenithOcclusion->srv.get() : nullptr;
	context->CSSetShaderResources(1, 1, &zenithOcclusion);
	context->CSSetShader(simulate, nullptr, 0);
	context->Dispatch(GetParticleRange() / 64, 1, 1);
	ID3D11ShaderResourceView* nullZenithOcclusion = nullptr;
	context->CSSetShaderResources(1, 1, &nullZenithOcclusion);

	ID3D11UnorderedAccessView* nullUAV = nullptr;
	context->CSSetUnorderedAccessViews(0, 1, &nullUAV, nullptr);

	const D3D11_VIEWPORT viewport{ 0.0f, 0.0f, resolution.x, resolution.y, 0.0f, 1.0f };
	context->RSSetViewports(1, &viewport);

	ID3D11RenderTargetView* renderTarget = REX::W32::AsReal(mainTarget.RTV);
	context->OMSetRenderTargets(1, &renderTarget, nullptr);
	context->OMSetBlendState(blendState.get(), nullptr, 0xFFFFFFFF);
	context->OMSetDepthStencilState(depthStencilState.get(), 0);
	context->RSSetState(rasterizerState.get());
	context->IASetInputLayout(nullptr);
	context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);

	ID3D11ShaderResourceView* particleSRV = particleBuffer->srv.get();
	context->VSSetConstantBuffers(0, 1, &frameBuffer);
	context->VSSetConstantBuffers(12, 1, &perFrame);
	context->VSSetShaderResources(0, 1, &particleSRV);
	context->VSSetShader(vertexShader, nullptr, 0);

	ID3D11ShaderResourceView* pixelResources[kPSResourceSlots] = { sceneDepth, REX::W32::AsReal(shadowMask.SRV) };
	ID3D11SamplerState* pixelSamplers[kPSSamplerSlots] = { sampler };
	context->PSSetConstantBuffers(0, 1, &frameBuffer);
	context->PSSetConstantBuffers(5, 2, sharedBuffers);
	context->PSSetConstantBuffers(12, 1, &perFrame);
	context->PSSetShaderResources(0, kPSResourceSlots, pixelResources);
	context->PSSetSamplers(0, kPSSamplerSlots, pixelSamplers);
	context->PSSetShader(pixelShader, nullptr, 0);

	context->DrawInstanced(4, GetParticleRange(), 0, 0);

	profiler->EndPass();

	backup.Restore(context);
}

void ParticleSim::DrawSettings()
{
	ImGui::Checkbox(T(TKEY("enabled"), "Enabled"), &settings.Enabled);

	if (ImGui::TreeNodeEx(T(TKEY("birds"), "Birds"), ImGuiTreeNodeFlags_DefaultOpen)) {
		ImGui::SliderFloat(T(TKEY("bird_intensity"), "Bird Flocks"), &settings.BirdIntensity, 0.0f, 3.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
		if (auto _tt = Util::HoverTooltipWrapper())
			ImGui::TextWrapped("%s", T(TKEY("bird_intensity_tooltip"), "Distant flocks crossing the sky in formation or circling high up, from dawn to dusk and most of all around sunrise and sunset. Rain, snow and gales keep them down. 0 turns them off."));
		ImGui::TreePop();
	}

	if (ImGui::TreeNodeEx(T(TKEY("fireflies"), "Fireflies"), ImGuiTreeNodeFlags_DefaultOpen)) {
		ImGui::SliderFloat(T(TKEY("firefly_intensity"), "Firefly Amount"), &settings.FireflyIntensity, 0.0f, 3.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
		if (auto _tt = Util::HoverTooltipWrapper()) {
			ImGui::TextWrapped("%s", T(TKEY("firefly_intensity_tooltip"), "Fireflies drifting and blinking over grass from dusk to dawn. Rain, snow, snowy ground and strong wind keep them away. 0 turns them off."));
		}
		ImGui::SliderFloat(T(TKEY("firefly_brightness"), "Firefly Brightness"), &settings.FireflyBrightness, 0.1f, 4.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
		ImGui::Checkbox(T(TKEY("fireflies_warm_months"), "Warm Months Only"), &settings.FirefliesWarmMonthsOnly);
		if (auto _tt = Util::HoverTooltipWrapper()) {
			ImGui::TextWrapped("%s", T(TKEY("fireflies_warm_months_tooltip"), "Fireflies only from Rain's Hand to Hearthfire, fewer in the months either side, none in winter."));
		}
		ImGui::TreePop();
	}

	if (ImGui::TreeNodeEx(T(TKEY("pollen"), "Pollen"), ImGuiTreeNodeFlags_DefaultOpen)) {
		ImGui::SliderFloat(T(TKEY("pollen_intensity"), "Pollen Amount"), &settings.PollenIntensity, 0.0f, 3.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
		if (auto _tt = Util::HoverTooltipWrapper()) {
			ImGui::TextWrapped("%s", T(TKEY("pollen_intensity_tooltip"), "Pollen drifting over grass and meadows on dry days from spring to autumn, catching the light when the sun is behind it. Snowy ground keeps it away. 0 turns it off."));
		}
		ImGui::TreePop();
	}

	if (ImGui::TreeNodeEx(T(TKEY("seed_puffs"), "Seed Puffs"), ImGuiTreeNodeFlags_DefaultOpen)) {
		ImGui::SliderFloat(T(TKEY("seed_puff_intensity"), "Seed Puff Amount"), &settings.SeedPuffIntensity, 0.0f, 3.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
		if (auto _tt = Util::HoverTooltipWrapper()) {
			ImGui::TextWrapped("%s", T(TKEY("seed_puff_intensity_tooltip"), "Seed puffs floating on the breeze over grassland, more in wind. Rain, snow, and wet or snowy ground keep them away. 0 turns them off."));
		}
		ImGui::TreePop();
	}

	ImGui::SliderFloat(T(TKEY("ambient_distance"), "Ambient Distance"), &settings.AmbientDistance, 200.0f, 3000.0f, "%.0f", ImGuiSliderFlags_AlwaysClamp);
	if (auto _tt = Util::HoverTooltipWrapper()) {
		ImGui::TextWrapped("%s", T(TKEY("ambient_distance_tooltip"), "How far from the camera (in game units) seed puffs, fireflies and pollen appear. Pollen stops at 500. More are spawned the further it reaches, so the density stays about the same."));
	}

	if (ImGui::TreeNodeEx(T(TKEY("dust"), "Dust"), ImGuiTreeNodeFlags_DefaultOpen)) {
		ImGui::SliderFloat(T(TKEY("dust_mote_intensity"), "Dust Motes"), &settings.DustMoteIntensity, 0.0f, 3.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
		if (auto _tt = Util::HoverTooltipWrapper())
			ImGui::TextWrapped("%s", T(TKEY("dust_mote_intensity_tooltip"), "Dust hanging in the air indoors by day, seen only where shafts of sunlight from Interior Sun catch it. 0 turns it off."));
		ImGui::TreePop();
	}
}

void ParticleSim::LoadSettings(json& o_json)
{
	settings = o_json;
	const Settings defaults{};
	auto sanitize = [](float& a_value, float a_default, float a_min, float a_max) {
		a_value = std::clamp(std::isfinite(a_value) ? a_value : a_default, a_min, a_max);
	};
	sanitize(settings.BirdIntensity, defaults.BirdIntensity, 0.0f, 3.0f);
	sanitize(settings.DustMoteIntensity, defaults.DustMoteIntensity, 0.0f, 3.0f);
	sanitize(settings.FireflyIntensity, defaults.FireflyIntensity, 0.0f, 3.0f);
	sanitize(settings.FireflyBrightness, defaults.FireflyBrightness, 0.1f, 4.0f);
	sanitize(settings.PollenIntensity, defaults.PollenIntensity, 0.0f, 3.0f);
	sanitize(settings.SeedPuffIntensity, defaults.SeedPuffIntensity, 0.0f, 3.0f);
	sanitize(settings.AmbientDistance, defaults.AmbientDistance, 200.0f, 3000.0f);
}

void ParticleSim::SaveSettings(json& o_json)
{
	o_json = settings;
}

void ParticleSim::RestoreDefaultSettings()
{
	settings = {};
	clearRequested = true;
}

#undef I18N_KEY_PREFIX
