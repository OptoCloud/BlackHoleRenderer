// Tests/TestCodes.hlsli - kernel ids of the GPU test harness, shared by ShaderTests.hlsl
// and Tests/TestGpuShaders.cpp (plain #defines, valid in both languages).

#ifndef TESTS_TEST_CODES_HLSLI
#define TESTS_TEST_CODES_HLSLI

#define TEST_EVAL       0u   // EvalKS, HamiltonianKS, RhsKS at a point
#define TEST_RK4        1u   // n fixed RK4StepKS steps, max |H| along the way
#define TEST_CAMRAY     2u   // GenerateCameraRayObsKS + its observer (CameraObserverKS) + RhsKS of the result
#define TEST_TETRAD     3u   // BuildTetradKS(ZamoFromK)
#define TEST_INTEGRATE  4u   // IntegrateKS with every body / disk off (pure geodesic)
#define TEST_REDSHIFT   5u   // DiskRedshift vs VolumeRedshift in the equatorial plane
#define TEST_SCALAR     6u   // SqrtKS, KerrRadiusKS
#define TEST_CAPTURE    7u   // GuaranteedCaptureKS (the integrator's early-out for plunging rays)
#define TEST_WEAKFIELD  8u   // WeakFieldDeflectionCore from a KS photon's own coordinate velocity
#define TEST_SKYDOPPLER 9u   // SkyDopplerKS / SkyColourTemperature (the sky's frequency shift)
#define TEST_STATICG    10u  // StaticEmitterRedshiftKS (object and companion star surfaces)
#define TEST_STARFIELD  12u  // StarfieldSky for one ray (a regression and timing kernel)
#define TEST_SKYABERR   11u  // SkyAberrate (the far tier's special-relativistic sky: direction and g)
#define TEST_STARKERNEL 13u  // SfKernelPixel / SfStarWeight / SfAddStar: one star over a 5 x 5 (and 9 x 9) pixel block
#define TEST_STARBANDS  14u  // the starfield's per-band tables (kSfJ, kSfA) recomputed from its functions
#define TEST_STARPATCH  15u  // StarfieldSky summed over a 16 x 16 grid of directions (energy checks)
#define TEST_LATTICEW   16u  // SfLatticeWeight: its mean over the hashed u and its change with accept
#define TEST_DISKCROSS  17u  // IntegrateKS with the thin disk on, every step cap scaled (convergence of the crossing)
#define TEST_REJECT     18u  // IntegrateKS with the Hamiltonian drift tolerance replaced (reject-exhaustion path)
#define TEST_NEARSTAR   19u  // StarfieldSky with a near-star buffer read by device address
#define TEST_PILOTJAC   20u  // PilotJacobianFit / PilotFitIsLinear on synthetic pilot samples

#endif // TESTS_TEST_CODES_HLSLI
