#!/bin/bash
# Source from an Apple silicon CLI or test build. Keep the device program
# embedded so the CLI needs neither Xcode nor external shader files.
gsc=src/engine/gpu/common/formats
metal=src/engine/gpu/metal
gsc_sources=("$metal"/runtime/{dispatch.metal,limits.hpp} src/engine/gpu/common/runtime/{frame_layout,math,png_layout}.cuh
    src/engine/gpu/common/image/{prediction,wavefront,palette}.cuh
    src/engine/gpu/common/entropy/bytes.cuh
    "$metal"/runtime/frame_scan_crc.metal
    "$metal"/image/{tile_transform,palette_index,palette_rans,prediction_model}.metal
    src/engine/gpu/common/entropy/{state_flush,predictive_rans}.cuh
    "$metal"/image/{wavefront_rans,predictor_fit,probability_tables}.metal
    "$metal"/entropy/{lz_delta,byte_rans}.metal
    "$metal"/png/{inflate,block_scan,row_filters}.metal
    src/engine/gpu/common/png/forecast.cuh
    "$metal"/png/match_predictor.metal src/engine/gpu/common/png/recipe.cuh
    "$metal"/png/{recipe_encode,recipe_decode,pixel_io}.metal)
embed_gsc_metal() {
    local file
    {
        printf 'R"gscmetal(\n'
        for file in "${gsc_sources[@]}"; do
            printf '\n#line 1 "%s"\n' "$file"
            sed '/^#pragma once$/d' "$file"
        done
        printf '\n)gscmetal"\n'
    } > "$1/gsc_metal.inc"
}
gsc_core=("$metal"/runtime/driver.mm "$gsc"/{gsc1,png,mpr1,gpb1,gsc_source,gsc_common_source,gsc_tiff_source}.cpp)
gsc_archive=("$gsc"/gsa1.cpp src/frontends/cli/gsa_commands.cpp)

gsc_cpu_source=(src/engine/archive/formats/jpeg_exact.cpp)
