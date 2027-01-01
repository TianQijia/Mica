#!/bin/bash
# One host implementation for every second-generation CLI configuration.
gsc=src/engine/gpu/common/formats
gsc_core=("$gsc"/{gsc1,gsc_viewer,gsc_batch,png,gpb1,gsc_source,gsc_common_source,gsc_tiff_source,verification}.cpp)
gsc_archive=("$gsc"/gsa1.cpp src/frontends/cli/gsa_commands.cpp)
gsc_cpu_source=(src/engine/archive/formats/jpeg_exact.cpp)
gsc_spd2=(src/engine/cpu/gsc/{bytes,packet,codec,palette,fit,predict,png,mpr1}.cpp)
# Keep the same choice as the CMake host-side SPD2 target.
gsc_simd_flags=()
case "${MICA_SPD2_SIMD:-AUTO}" in
  AUTO) ;;
  SCALAR) gsc_simd_flags=(-DMICA_GSC_FORCE_SCALAR=1) ;;
  NATIVE) gsc_simd_flags=(-DMICA_GSC_FORCE_NATIVE=1) ;;
  *) echo 'MICA_SPD2_SIMD must be AUTO, SCALAR or NATIVE' >&2; return 2 ;;
esac
