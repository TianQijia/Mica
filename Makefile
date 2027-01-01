.PHONY: build build-cpu test test-spd2 test-gui test-large test-metal package release benchmark-tools
build:
	./scripts/build.sh
build-cpu:
	./src/decoder/build-mac.sh
	SHC_BACKEND=cpu MICA_BINDIR="$(CURDIR)/build/cpu/bin" ./scripts/macos/build-studio.sh
	SHPACK_BACKEND=cpu SHPACK_OUT="$(CURDIR)/build/cpu/bin/shpack" ./scripts/macos/build-archive.sh
test-spd2:
	./scripts/macos/test-spd2.sh
benchmark-tools:
	./scripts/macos/build-studio.sh --benchmark
test:
	./scripts/test.sh
test-metal:
	./scripts/macos/test-metal.sh
test-gui:
	./scripts/test.sh --gui
test-large:
	python3 -B tests/integration/test_large_images.py --square
package:
	python3 -B scripts/package.py
release:
	$(MAKE) build
	$(MAKE) test
	$(MAKE) package
