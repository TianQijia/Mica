.PHONY: build test test-gui test-large test-metal package release benchmark-tools
build:
	./scripts/build.sh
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
