// SPDX-FileCopyrightText: 2026 gelaunch contributors
// Amethyst Mod Manager integration: a launcher-provider plugin that lists gelaunch's programs.
// Only active when Amethyst's config folder exists.

#pragma once

#include "launcher.h"

namespace Amethyst
{

/// Installs or updates the bundled plugin in $XDG_CONFIG_HOME/AmethystModManager/Plugins/gelaunch.
void installPlugin();
/// Rewrites <dataDir>/amethyst.json, the entries the plugin hands to Amethyst.
void writeLibrary(const QList<Launcher::Install> &installs);

}
