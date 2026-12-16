#pragma once

// App/Calibration.h - the calibration cache (calibration.json): the full renderer's learned
// cost per trace unit, keyed by GPU, render size, samples and the traced body's step limits.

namespace bhr {

class  TileRenderer;
struct BlackHoleParams;

// Seeds the renderer's unit costs from the cache (a job's first frames are then full size).
void SeedCalibration(TileRenderer& tile, const BlackHoleParams& body, int ssaa);
// Stores what the renderer measured (a finished job).
void SaveCalibration(const TileRenderer& tile, const BlackHoleParams& body);

} // namespace bhr
