.PHONY: build test test-gui test-large package release
build:
	./scripts/build.sh
test:
	./scripts/test.sh
test-gui:
	./scripts/test.sh --gui
test-large:
	python3 -B src/archive/tests/test_large_images.py --square
package:
	python3 -B scripts/package.py
release:
	$(MAKE) build
	$(MAKE) test
	$(MAKE) package
