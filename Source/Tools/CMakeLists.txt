# SkyPreview: CPU look-dev renders of the procedural sky (the shared SkyModel.hlsli,
# hashed star field included) to PNG, without booting the app and its GPU sky cubemap.
add_executable(SkyPreview SkyPreview.cpp)
target_link_libraries(SkyPreview PRIVATE Sky Utils Assets)   # Assets: the PNG writer

# The standalone CPU LensFlare/FilmGrain tools were retired:
# their effects now live once in the shared PostProcessCore, run on CUDA/CPU, and
# are exposed by the standalone PostProcessor CLI (Source/PostProcessor).

