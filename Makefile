.PHONY: build test install install-no-launch build-go test-go install-go install-go-no-launch

# Make expands exported command-line variables even for $(shell uname ...).
# Pass only the literal value below, without evaluating make syntax in paths.
unexport PREFIX

ifeq ($(OS),Windows_NT)
PS = powershell -NoProfile -ExecutionPolicy Bypass -File
BUILD = $(PS) scripts/bundle-blood-windows.ps1
TEST = $(PS) scripts/test-blood-windows.ps1
INSTALL = $(PS) scripts/install-windows.ps1
GO_INSTALL = $(PS) scripts/install-windows.ps1 -GoBuild
else ifeq ($(shell uname -s),Darwin)
BUILD = ./scripts/bundle-blood-macos.sh
TEST = ./scripts/test-blood-unix.sh
INSTALL = ./scripts/install-macos.sh
BLOOD_INSTALL = ./scripts/install-blood-macos.sh
GO_INSTALL = ./scripts/install-macos.sh --go
NO_LAUNCH = --no-launch
else ifeq ($(shell uname -s),Linux)
BUILD = ./scripts/bundle-blood-linux.sh --native
TEST = ./scripts/test-blood-unix.sh
INSTALL = ./scripts/install-linux.sh
BLOOD_INSTALL = ./scripts/install-blood-linux.sh
GO_INSTALL = ./scripts/install-go-linux.sh
ifdef PREFIX
export PLANCK_INSTALL_PREFIX := $(value PREFIX)
INSTALL_PREFIX = --prefix "$$PLANCK_INSTALL_PREFIX"
endif
else
UNSUPPORTED = $(error Planck requires macOS, Windows or Linux)
BUILD = $(UNSUPPORTED)
TEST = $(UNSUPPORTED)
INSTALL = $(UNSUPPORTED)
GO_INSTALL = $(UNSUPPORTED)
endif

build:
	$(BUILD)

test:
	$(TEST)

install:
	$(INSTALL) $(INSTALL_PREFIX)

install-no-launch:
	$(INSTALL) $(INSTALL_PREFIX) $(NO_LAUNCH)

ifdef BLOOD_INSTALL
.PHONY: install-blood
install-blood:
	$(BLOOD_INSTALL) $(INSTALL_PREFIX)
endif

# Keep the Go reference available for comparison and interoperability tests.
GO_DIST_DIR ?= dist/go
build-go: export CGO_ENABLED = 0
build-go:
	go build -o "$(GO_DIST_DIR)/" ./cmd/planck-client ./cmd/planck-host

test-go:
	go test ./...

install-go:
	$(GO_INSTALL) $(INSTALL_PREFIX)

install-go-no-launch:
	$(GO_INSTALL) $(INSTALL_PREFIX) $(NO_LAUNCH)
