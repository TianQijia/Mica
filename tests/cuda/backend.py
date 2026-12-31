"""Native GSC1/GSA1 test parameters for the selected platform."""
import sys

METAL = sys.platform == "darwin"
DEVICE = "metal" if METAL else "nvidia"
PACK = "--metal" if METAL else "--cuda"
BUDGET = "MICA_METAL_MEMORY_MIB" if METAL else "MICA_CUDA_MEMORY_MIB"
