#include "NativeMenu/NativeMenu.h"

#include "Features/RadianceCascades.h"
#include "Globals.h"
#include "I18n/I18n.h"

namespace
{
	float __stdcall GetRadianceCascadesEnabled()
	{
		return globals::features::radianceCascades.settings.Enabled ? 1.0f : 0.0f;
	}

	void __stdcall SetRadianceCascadesEnabled(float v)
	{
		auto& rc = globals::features::radianceCascades;
		rc.settings.Enabled = v != 0.0f;
		rc.userSettings.Enabled = rc.settings.Enabled;
	}

	bool __stdcall IsRadianceCascadesEditable()
	{
		auto& rc = globals::features::radianceCascades;
		return !rc.appliedE11Overlay.active && NativeMenu::IsFeatureEditable(rc.GetShortName());
	}
}

namespace NativeMenu
{
	std::vector<Row> GIRows()
	{
		std::vector<Row> rows;
		if (globals::features::radianceCascades.loaded) {
			rows.push_back(Checkbox(T("feature.radiance_cascades.name", "Radiance Cascades GI"), &GetRadianceCascadesEnabled, &SetRadianceCascadesEnabled,
				RadianceCascades::Settings{}.Enabled ? 1.0f : 0.0f,
				T("feature.radiance_cascades.native_menu_description",
					"Adds indirect lighting and ambient occlusion: light bounced off nearby surfaces, and soft shadowing in corners and creases."),
				&IsRadianceCascadesEditable));
		}
		return rows;
	}
}
