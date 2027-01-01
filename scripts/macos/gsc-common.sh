#!/bin/bash
# One host implementation for every second-generation CLI configuration.
gsc=src/engine/gpu/common/formats
gsc_core=("$gsc"/{gsc1,png,gpb1,gsc_source,gsc_common_source,gsc_tiff_source}.cpp)
gsc_archive=("$gsc"/gsa1.cpp src/frontends/cli/gsa_commands.cpp)
gsc_cpu_source=(src/engine/archive/formats/jpeg_exact.cpp)
gsc_spd2=(src/engine/cpu/gsc/{bytes,packet,codec,palette,fit,predict,png,mpr1}.cpp)
