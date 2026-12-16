#pragma once

// App/AppParts.h - the complete types of the parts App/Application.h holds by pointer, for
// the application's own source files (the composition root). Nothing else includes it.

#include "App/Frame/FarProbe.h"
#include "App/Frame/TracerDeps.h"
#include "App/KeyBindings.h"
#include "App/NearStarStream.h"
#include "App/State/LiveView.h"
#include "App/Ui/Gui.h"
#include "App/VrState.h"
#include "BlackHole/TileRenderer.h"
#include "PostProcessGpu/GpuPostChain.h"
#include "Renderer/BootProgress.h"
#include "Renderer/Renderer.h"
