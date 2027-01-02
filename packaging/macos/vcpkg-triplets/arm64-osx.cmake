# vcpkg's own arm64-osx triplet, plus the lowest macOS the release runs on. The workflow names this
# folder in VCPKG_OVERLAY_TRIPLETS on its macOS legs, so every dependency is built for that
# version instead of the build machine's own. Keep the number equal to MACOS_MINIMUM in
# .github/workflows/build_and_test.yml; the workflow's "Verify the package's minimum macOS" step
# fails when a library is built for anything newer.
set(VCPKG_TARGET_ARCHITECTURE arm64)
set(VCPKG_CRT_LINKAGE dynamic)
set(VCPKG_LIBRARY_LINKAGE static)

set(VCPKG_CMAKE_SYSTEM_NAME Darwin)
set(VCPKG_OSX_ARCHITECTURES arm64)
set(VCPKG_OSX_DEPLOYMENT_TARGET 14.0)
