#include "BirdFlocks.h"

#include "Deferred.h"
#include "Features/Effects11/D3D11StateBackup.h"
#include "Features/ExponentialHeightFog.h"
#include "Features/IBL.h"
#include "Features/PhysicalSky.h"
#include "Globals.h"
#include "ShaderCache.h"
#include "State.h"
#include "Utils/D3D.h"
#include "Utils/DebugSection.h"
#include "Utils/Game.h"
#include "Utils/UI.h"

#define I18N_KEY_PREFIX "feature.bird_flocks."

NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(BirdFlocks::Settings, Enabled, Amount)

namespace
{
	constexpr float kMaxAmount = 3.0f;
	constexpr float kFlocksPerSecond = 1.0f / 30.0f;
	constexpr float kFadeSeconds = 3.0f;
	constexpr float kTeleportDistance = 4096.0f;
	constexpr float kFarFadeStart = 9000.0f;
	constexpr float kFarFadeEnd = 12000.0f;
	constexpr float kNearFadeStart = 8.0f;
	constexpr float kNearFadeEnd = 48.0f;
	constexpr float kGravity = 686.0f;  // 9.8 m/s^2

	float Smoothstep(float a_edge0, float a_edge1, float a_value)
	{
		const float t = std::clamp((a_value - a_edge0) / (a_edge1 - a_edge0), 0.0f, 1.0f);
		return t * t * (3.0f - 2.0f * t);
	}

	// no fast travel in sovngarde, soul cairn or apocrypha
	bool IsOpenWorld()
	{
		const auto sky = globals::game::sky;
		if (Util::IsInterior() || !sky || sky->mode.get() != RE::Sky::Mode::kFull)
			return false;
		const auto tes = globals::game::tes;
		const auto worldSpace = tes ? tes->GetRuntimeData2().worldSpace : nullptr;
		return worldSpace && worldSpace->flags.none(RE::TESWorldSpace::Flag::kCantFastTravel);
	}

	struct BSShaderAccumulator_RenderEffects
	{
		static void thunk(RE::BSShaderAccumulator* a_accumulator, uint32_t a_renderFlags)
		{
			globals::features::birdFlocks.Render(a_accumulator);
			func(a_accumulator, a_renderFlags);
		}
		static inline REL::Relocation<decltype(thunk)> func;
	};
}

void BirdFlocks::PostPostLoad()
{
	stl::detour_thunk<BSShaderAccumulator_RenderEffects>(REL::RelocationID(99940, 106585));
	logger::info("[BirdFlocks] Installed hooks");
}

float BirdFlocks::GetActivity()
{
	const auto calendar = RE::Calendar::GetSingleton();
	const auto sky = globals::game::sky;
	if (!calendar || !sky)
		return 0.0f;
	if (sky->currentWeather && sky->currentWeather->data.flags.any(RE::TESWeather::WeatherDataFlag::kRainy, RE::TESWeather::WeatherDataFlag::kSnow))
		return 0.0f;

	const float hour = calendar->GetHour();
	const float day = Smoothstep(5.0f, 6.5f, hour) * (1.0f - Smoothstep(19.5f, 21.0f, hour));
	const float dawn = 1.0f - Smoothstep(0.5f, 2.5f, std::abs(hour - 7.0f));
	const float dusk = 1.0f - Smoothstep(0.5f, 2.0f, std::abs(hour - 19.0f));

	const uint32_t month = calendar->GetMonth();
	float season = 0.5f;
	if (month >= 3 && month <= 8)
		season = 1.0f;
	else if (month == 2 || month == 9)
		season = 0.75f;

	const float calm = 1.0f - Smoothstep(0.8f, 1.0f, std::clamp(sky->windSpeed, 0.0f, 1.0f));
	return day * (0.5f + 0.5f * std::max(dawn, dusk)) * season * calm;
}

float BirdFlocks::NextRandom()
{
	randomState ^= randomState << 13;
	randomState ^= randomState >> 17;
	randomState ^= randomState << 5;
	return static_cast<float>(randomState & 0xFFFFFFu) / 16777216.0f;
}

float BirdFlocks::NextRandom(float a_min, float a_max)
{
	return a_min + (a_max - a_min) * NextRandom();
}

void BirdFlocks::Reset()
{
	if (!settings.Enabled || !IsOpenWorld()) {
		flocks.clear();
		budget = 0.0f;
		spawnRequested = false;
		return;
	}
	const auto ui = globals::game::ui;
	if (ui && ui->GameIsPaused())
		return;

	const auto& cameraPosition = globals::game::frameBufferCached.GetCameraPosAdjust();
	const float3 camera{ cameraPosition.x, cameraPosition.y, cameraPosition.z };
	if (float3::Distance(camera, lastCamera) > kTeleportDistance)
		flocks.clear();
	lastCamera = camera;

	const float deltaTime = std::clamp(RE::GetSecondsSinceLastFrame(), 0.0f, 0.1f);
	const float activity = GetActivity();
	for (auto& flock : flocks) {
		flock.age += deltaTime;
		if (activity <= 0.0f && !flock.summoned)
			flock.life = std::min(flock.life, flock.age + kFadeSeconds);
	}
	std::erase_if(flocks, [](const Flock& a_flock) { return a_flock.age >= a_flock.life; });

	budget = std::min(budget + kFlocksPerSecond * settings.Amount * activity * deltaTime, 1.0f);
	if (flocks.size() >= kMaxFlocks)
		return;
	if (spawnRequested) {
		spawnRequested = false;
		SpawnFlock(camera, true);
	} else if (budget >= 1.0f) {
		budget = 0.0f;
		SpawnFlock(camera, false);
	}
}

void BirdFlocks::SpawnFlock(const float3& a_camera, bool a_summoned)
{
	// mostly where the player looks
	float angle = NextRandom(0.0f, DirectX::XM_2PI);
	if (const auto camera = RE::Main::WorldRootCamera(); camera && NextRandom() < 0.7f) {
		const auto& rotate = camera->world.rotate;
		angle = std::atan2(rotate.entry[1][0], rotate.entry[0][0]) + NextRandom(-1.0f, 1.0f);
	}

	const bool circling = NextRandom() < 0.4f;
	const float distance = circling ? NextRandom(1800.0f, 4200.0f) : NextRandom(3500.0f, 6000.0f);
	const float2 toward{ std::cos(angle), std::sin(angle) };

	Flock flock;
	flock.summoned = a_summoned;
	flock.origin = { a_camera.x + toward.x * distance, a_camera.y + toward.y * distance, a_camera.z };
	float land = a_camera.z;
	if (const auto tes = globals::game::tes; tes && tes->GetLandHeight({ flock.origin.x, flock.origin.y, flock.origin.z }, land) && std::isfinite(land))
		flock.origin.z = std::max(land, a_camera.z);
	flock.origin.z += NextRandom(900.0f, 2400.0f);
	flock.size = NextRandom(26.0f, 34.0f);
	if (NextRandom() < 0.3f)
		flock.size *= 1.5f;
	flock.life = NextRandom(36.0f, 48.0f);

	if (circling) {
		const uint32_t count = 4 + static_cast<uint32_t>(NextRandom() * 8.0f);
		const float direction = NextRandom() < 0.5f ? -1.0f : 1.0f;
		for (uint32_t i = 0; i < count; ++i) {
			Bird bird;
			bird.offset = { NextRandom(250.0f, 700.0f), NextRandom(0.0f, DirectX::XM_2PI) };
			bird.height = NextRandom(-150.0f, 150.0f);
			bird.turn = direction * NextRandom(300.0f, 420.0f) / bird.offset.x;
			bird.seed = NextRandom();
			bird.shade = NextRandom(0.7f, 1.3f);
			flock.birds.push_back(bird);
		}
	} else {
		// aim past the camera
		const float side = NextRandom() < 0.5f ? -1.0f : 1.0f;
		const float lateral = NextRandom(1500.0f, 4000.0f) * side;
		flock.heading = float2{ a_camera.x - toward.y * lateral - flock.origin.x, a_camera.y + toward.x * lateral - flock.origin.y };
		flock.heading.Normalize();
		flock.speed = NextRandom(420.0f, 560.0f);
		const uint32_t count = 7 + static_cast<uint32_t>(NextRandom() * 16.0f);
		const float spacing = NextRandom(70.0f, 110.0f);
		for (uint32_t i = 0; i < count; ++i) {
			const float row = static_cast<float>((i + 1) / 2);
			const float arm = i % 2 == 0 ? 1.0f : -1.0f;
			Bird bird;
			bird.offset = { -row * spacing + NextRandom(-15.0f, 15.0f), row * arm * spacing * 0.8f + NextRandom(-15.0f, 15.0f) };
			bird.height = NextRandom(-15.0f, 15.0f);
			bird.seed = NextRandom();
			bird.shade = NextRandom(0.7f, 1.3f);
			flock.birds.push_back(bird);
		}
	}
	flocks.push_back(std::move(flock));
}

uint32_t BirdFlocks::GatherInstances(const float3& a_camera)
{
	instances.clear();
	for (const auto& flock : flocks) {
		const float fade = Smoothstep(0.0f, kFadeSeconds, flock.age) * (1.0f - Smoothstep(flock.life - kFadeSeconds, flock.life, flock.age));
		for (const auto& bird : flock.birds) {
			const float phase = bird.seed * DirectX::XM_2PI;
			BirdInstance instance{};
			float3 position = flock.origin;
			float flapping = 1.0f;
			if (bird.turn != 0.0f) {
				const float angle = bird.offset.y + bird.turn * flock.age;
				const float2 direction{ std::cos(angle), std::sin(angle) };
				const float turnSign = std::copysign(1.0f, bird.turn);
				position += float3{ direction.x * bird.offset.x, direction.y * bird.offset.x, bird.height + std::sin(flock.age * 0.35f + phase) * 60.0f };
				instance.forward = { -direction.y * turnSign, direction.x * turnSign, 0.0f };
				// bank into the turn
				instance.roll = -std::atan(bird.turn * std::abs(bird.turn) * bird.offset.x / kGravity);
				flapping = Smoothstep(0.6f, 0.9f, std::sin(flock.age * 0.45f + bird.seed * 17.0f));
			} else {
				const float along = flock.speed * flock.age + bird.offset.x;
				position += float3{ flock.heading.x * along - flock.heading.y * bird.offset.y, flock.heading.y * along + flock.heading.x * bird.offset.y, bird.height + std::sin(flock.age * 1.3f + phase) * 5.0f };
				instance.forward = { flock.heading.x, flock.heading.y, 0.0f };
			}
			instance.position = position - a_camera;
			const float distance = instance.position.Length();
			instance.alpha = fade * (1.0f - Smoothstep(kFarFadeStart, kFarFadeEnd, distance)) * Smoothstep(kNearFadeStart, kNearFadeEnd, distance);
			if (instance.alpha <= 0.0f)
				continue;
			const float beat = std::sin(flock.age * std::lerp(20.0f, 26.0f, bird.seed) + bird.seed * 40.0f);
			instance.wingAngle = std::lerp(0.12f, 0.1f + 0.6f * beat, flapping);
			instance.size = flock.size;
			instance.shade = bird.shade;
			instances.push_back(instance);
		}
	}
	return static_cast<uint32_t>(instances.size());
}

BirdFlocks::FogData BirdFlocks::GetFogData()
{
	FogData data{};
	const auto smState = globals::game::smState;
	const auto sceneNode = smState ? smState->shadowSceneNode[0] : nullptr;
	const auto fog = sceneNode ? sceneNode->GetRuntimeData().fogProperty : nullptr;
	if (!fog)
		return data;
	const float range = fog->farDistance - fog->nearDistance;
	if (!std::isfinite(range) || range <= 1.0f)
		return data;
	data.params = { fog->nearDistance / range, 1.0f / range, std::max(fog->power, 0.0f), std::clamp(fog->clamp, 0.0f, 1.0f) };
	data.nearColor = { fog->nearColor.red, fog->nearColor.green, fog->nearColor.blue, 0.0f };
	data.farColor = { fog->farColor.red, fog->farColor.green, fog->farColor.blue, 0.0f };
	return data;
}

void BirdFlocks::Render(RE::BSShaderAccumulator* a_accumulator)
{
	if (!loaded || flocks.empty() || !a_accumulator)
		return;

	const auto state = globals::state;
	if (!state || !state->inWorld || state->isMapMenuOpen || !globals::shaderCache->IsEnabled())
		return;
	if (state->permutationData.ExtraShaderDescriptor & static_cast<uint32_t>(State::ExtraShaderDescriptors::IsReflections))
		return;

	const auto smState = globals::game::smState;
	if (a_accumulator->GetRuntimeFlags().firstPerson || !smState || a_accumulator->GetRuntimeData().activeShadowSceneNode != smState->shadowSceneNode[0])
		return;

	if (lastRenderedFrame == state->frameCount)
		return;
	lastRenderedFrame = state->frameCount;

	const auto& cameraPosition = globals::game::frameBufferCached.GetCameraPosAdjust();
	if (const uint32_t count = GatherInstances({ cameraPosition.x, cameraPosition.y, cameraPosition.z }))
		Draw(count);
}

void BirdFlocks::Draw(uint32_t a_count)
{
	const auto context = globals::d3d::context;
	const auto renderer = globals::game::renderer;
	const auto birdVS = GetVertexShader();
	const auto birdPS = GetPixelShader();
	if (!context || !renderer || !birdVS || !birdPS)
		return;

	auto mainTarget = renderer->GetRuntimeData().renderTargets[globals::deferred->forwardRenderTargets[0]];
	auto sceneDepth = Util::GetCurrentSceneDepthSRV(false);
	if (!mainTarget.RTV || !mainTarget.texture || !sceneDepth)
		return;

	D3D11_TEXTURE2D_DESC textureDesc{};
	REX::W32::AsReal(mainTarget.texture)->GetDesc(&textureDesc);

	Effects11Util::D3D11FullStateBackup backup;
	backup.Save(context);

	const auto profiler = globals::profiler;
	profiler->BeginPass("BirdFlocks::Draw");

	instanceBuffer->UpdatePartial(instances.data(), sizeof(BirdInstance) * a_count);
	fogBuffer->Update(GetFogData());

	const float2 resolution = Util::ConvertToDynamic(float2{ static_cast<float>(textureDesc.Width), static_cast<float>(textureDesc.Height) });
	const D3D11_VIEWPORT viewport{ 0.0f, 0.0f, resolution.x, resolution.y, 0.0f, 1.0f };
	context->RSSetViewports(1, &viewport);
	context->RSSetState(rasterizerState.get());
	context->OMSetRenderTargets(1, REX::W32::AsReal(&mainTarget.RTV), nullptr);
	context->OMSetBlendState(blendState.get(), nullptr, 0xFFFFFFFF);
	context->OMSetDepthStencilState(depthStencilState.get(), 0);
	context->IASetInputLayout(nullptr);
	context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

	ID3D11Buffer* fog = fogBuffer->CB();
	ID3D11Buffer* perFrame = *globals::game::perFrame.get();
	ID3D11Buffer* sharedBuffers[2] = { globals::state->sharedDataCB->CB(), globals::state->featureDataCB->CB() };
	ID3D11ShaderResourceView* birds = instanceBuffer->SRV();
	context->VSSetShader(birdVS, nullptr, 0);
	context->VSSetConstantBuffers(5, 2, sharedBuffers);
	context->VSSetConstantBuffers(12, 1, &perFrame);
	context->VSSetShaderResources(0, 1, &birds);

	ID3D11SamplerState* sampler = linearSampler.get();
	context->PSSetShader(birdPS, nullptr, 0);
	context->PSSetConstantBuffers(0, 1, &fog);
	context->PSSetConstantBuffers(5, 2, sharedBuffers);
	context->PSSetConstantBuffers(12, 1, &perFrame);
	context->PSSetShaderResources(0, 1, &sceneDepth);
	context->PSSetSamplers(0, 1, &sampler);

	constexpr UINT kBirdVertices = 18;
	context->DrawInstanced(kBirdVertices, a_count, 0, 0);

	profiler->EndPass();
	backup.Restore(context);
}

void BirdFlocks::SetupResources()
{
	const auto device = globals::d3d::device;
	constexpr uint32_t kMaxBirds = kMaxFlocks * kMaxFlockBirds;
	instances.reserve(kMaxBirds);
	instanceBuffer = std::make_unique<StructuredBuffer>(StructuredBufferDesc<BirdInstance>(static_cast<uint64_t>(kMaxBirds), false, true), kMaxBirds, "BirdFlocks::Instances");
	instanceBuffer->CreateSRV();
	fogBuffer = std::make_unique<ConstantBuffer>(ConstantBufferDesc<FogData>(), "BirdFlocks::FogCB");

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
	Util::SetResourceName(blendState.get(), "BirdFlocks::BlendState");

	D3D11_RASTERIZER_DESC rasterizerDesc{};
	rasterizerDesc.FillMode = D3D11_FILL_SOLID;
	rasterizerDesc.CullMode = D3D11_CULL_NONE;
	rasterizerDesc.DepthClipEnable = TRUE;
	DX::ThrowIfFailed(device->CreateRasterizerState(&rasterizerDesc, rasterizerState.put()));
	Util::SetResourceName(rasterizerState.get(), "BirdFlocks::RasterizerState");

	D3D11_DEPTH_STENCIL_DESC depthDesc{};
	depthDesc.DepthEnable = FALSE;
	depthDesc.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
	depthDesc.DepthFunc = D3D11_COMPARISON_ALWAYS;
	DX::ThrowIfFailed(device->CreateDepthStencilState(&depthDesc, depthStencilState.put()));
	Util::SetResourceName(depthStencilState.get(), "BirdFlocks::DepthStencilState");

	D3D11_SAMPLER_DESC samplerDesc{};
	samplerDesc.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
	samplerDesc.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
	samplerDesc.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
	samplerDesc.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
	samplerDesc.MaxAnisotropy = 1;
	samplerDesc.ComparisonFunc = D3D11_COMPARISON_NEVER;
	samplerDesc.MaxLOD = D3D11_FLOAT32_MAX;
	DX::ThrowIfFailed(device->CreateSamplerState(&samplerDesc, linearSampler.put()));
	Util::SetResourceName(linearSampler.get(), "BirdFlocks::LinearSampler");

	GetVertexShader();
	GetPixelShader();
}

ID3D11VertexShader* BirdFlocks::GetVertexShader()
{
	if (!vertexShader && !shaderCompileFailed) {
		vertexShader.attach(static_cast<ID3D11VertexShader*>(Util::CompileShader(L"Data\\Shaders\\BirdFlocks\\BirdVS.hlsl", {}, "vs_5_0")));
		shaderCompileFailed = !vertexShader;
	}
	return vertexShader.get();
}

ID3D11PixelShader* BirdFlocks::GetPixelShader()
{
	if (!pixelShader && !shaderCompileFailed) {
		std::vector<std::pair<const char*, const char*>> defines;
		if (globals::features::physicalSky.loaded)
			defines.push_back({ "PHYSICAL_SKY", nullptr });
		if (globals::features::exponentialHeightFog.loaded)
			defines.push_back({ "EXP_HEIGHT_FOG", nullptr });
		if (globals::features::ibl.loaded)
			defines.push_back({ "IBL", nullptr });
		pixelShader.attach(static_cast<ID3D11PixelShader*>(Util::CompileShader(L"Data\\Shaders\\BirdFlocks\\BirdPS.hlsl", defines, "ps_5_0")));
		shaderCompileFailed = !pixelShader;
	}
	return pixelShader.get();
}

void BirdFlocks::ClearShaderCache()
{
	vertexShader = nullptr;
	pixelShader = nullptr;
	shaderCompileFailed = false;
	GetVertexShader();
	GetPixelShader();
}

void BirdFlocks::DrawSettings()
{
	ImGui::Checkbox(T(TKEY("enabled"), "Enabled"), &settings.Enabled);
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::TextWrapped("%s", T(TKEY("enabled_tooltip"), "Shows flocks of birds in open worlds. They cost next to nothing while no flock is in the sky."));
	ImGui::SliderFloat(T(TKEY("amount"), "Amount"), &settings.Amount, 0.0f, kMaxAmount, "%.2f", ImGuiSliderFlags_AlwaysClamp);
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::TextWrapped("%s", T(TKEY("amount_tooltip"), "How often a flock appears. 1 gives about two a minute around sunrise and half as many at midday."));
}

void BirdFlocks::DrawDebugSection()
{
	Util::DebugSection section;
	if (!section)
		return;
	if (Util::Button(T(TKEY("spawn_flock"), "Spawn Flock")))
		spawnRequested = true;
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::TextWrapped("%s", T(TKEY("spawn_flock_tooltip"), "Sends one flock now, at any hour and in any weather. Open worlds only."));
	ImGui::Text(T(TKEY("flock_count"), "Flocks: %d"), static_cast<int>(flocks.size()));
}

void BirdFlocks::LoadSettings(json& o_json)
{
	settings = o_json;
	if (!std::isfinite(settings.Amount))
		settings.Amount = Settings{}.Amount;
	settings.Amount = std::clamp(settings.Amount, 0.0f, kMaxAmount);
}

void BirdFlocks::SaveSettings(json& o_json)
{
	o_json = settings;
}

void BirdFlocks::RestoreDefaultSettings()
{
	settings = {};
}

#undef I18N_KEY_PREFIX
