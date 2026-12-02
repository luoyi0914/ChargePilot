VERSION ?= 1.0.1
ZIP_OUT := charge_pilot_v$(VERSION).zip

CORE_SRCS := src/exec_util.c src/config.c src/predictor.c src/engine.c src/hal.c src/scene.c src/telemetry.c
ALL_SRCS := $(CORE_SRCS) src/main.c
HEADERS := src/common.h src/exec_util.h src/config.h src/predictor.h src/engine.h src/hal.h src/scene.h src/telemetry.h

WARN_FLAGS := -Wall -Wextra -Werror
FIXTURE_CSV := tests/fixtures/warsaw_oem_replay.csv

# Auto-detect local Android hachimia glibc sandbox toolchain vs standard Linux cross-compiler
HACHIMIA_CC := /data/user/0/ha.chi.mia/files/loader-bin/aarch64-linux-android-clang
HACHIMIA_GLIB := /data/user/0/ha.chi.mia/files/usr/glibc/lib
HACHIMIA_GINC := /data/user/0/ha.chi.mia/files/usr/glibc/include
HACHIMIA_RT := /data/user/0/ha.chi.mia/files/usr/lib/clang/21/lib/linux/libclang_rt.builtins-aarch64-android.a

ifeq ($(origin CROSS_CC), undefined)
ifneq ($(wildcard $(HACHIMIA_CC)),)
  USE_HACHIMIA_TOOLCHAIN := 1
endif
endif

ifdef USE_HACHIMIA_TOOLCHAIN
  HOST_CC ?= $(HACHIMIA_CC)
  STRIP ?= llvm-strip
  BUILD_EXEC_DIR ?= /data/user/0/ha.chi.mia/files/home/.cache/charge-pilot-build
  STATIC_BUILD_CMD = $(HACHIMIA_CC) \
    --target=aarch64-linux-gnu --sysroot=/data/user/0/ha.chi.mia/files/usr/glibc \
    -isystem $(HACHIMIA_GINC) -O2 $(WARN_FLAGS) -DCP_STATIC_GLIBC \
    -fno-PIC -fno-PIE -fno-unwind-tables -fno-asynchronous-unwind-tables -static -nostdlib \
    $(HACHIMIA_GLIB)/crt1.o $(HACHIMIA_GLIB)/crti.o $(ALL_SRCS) \
    -Wl,--start-group $(HACHIMIA_GLIB)/libc.a $(HACHIMIA_GLIB)/libm-2.44-0.a $(HACHIMIA_GLIB)/libmvec.a $(HACHIMIA_RT) -Wl,--end-group \
    $(HACHIMIA_GLIB)/crtn.o -o module/bin/charged
else
  CROSS_CC ?= aarch64-linux-gnu-gcc
  HOST_CC ?= gcc
  STRIP ?= aarch64-linux-gnu-strip
  BUILD_EXEC_DIR ?= build/test-bin
  WARN_FLAGS := -Wall -Wextra -Werror -Wno-format-truncation
  STATIC_BUILD_CMD = $(CROSS_CC) -O2 $(WARN_FLAGS) -static $(ALL_SRCS) -lm -o module/bin/charged
endif

HOST_CFLAGS := -O2 $(WARN_FLAGS)

.PHONY: all daemon test lint package clean

all: daemon

daemon: module/bin/charged

module/bin/charged: $(ALL_SRCS) $(HEADERS)
	@mkdir -p module/bin
	$(STATIC_BUILD_CMD)
	@$(STRIP) --strip-all module/bin/charged 2>/dev/null || true
	@file module/bin/charged

lint:
	@for f in module/customize.sh module/service.sh module/uninstall.sh module/action.sh \
	  module/META-INF/com/google/android/update-binary probe_device.sh tests/mock_loop_test.sh; do \
	  sh -n "$$f" || exit 1; \
	done
	@echo "PASS: all shell scripts passed sh -n"

test: lint
	@mkdir -p "$(BUILD_EXEC_DIR)"
	$(HOST_CC) $(HOST_CFLAGS) src/predictor.c tests/test_predictor.c -lm -o "$(BUILD_EXEC_DIR)/test_predictor"
	$(HOST_CC) $(HOST_CFLAGS) src/exec_util.c src/config.c src/predictor.c src/engine.c src/hal.c src/scene.c tests/test_engine.c -lm -o "$(BUILD_EXEC_DIR)/test_engine"
	$(HOST_CC) $(HOST_CFLAGS) $(ALL_SRCS) -lm -o "$(BUILD_EXEC_DIR)/charged_host"
	"$(BUILD_EXEC_DIR)/test_predictor" "$(FIXTURE_CSV)"
	TMPDIR="$(BUILD_EXEC_DIR)" "$(BUILD_EXEC_DIR)/test_engine"
	TMPDIR="$(BUILD_EXEC_DIR)" sh tests/mock_loop_test.sh "$(BUILD_EXEC_DIR)/charged_host"
	node tests/test_webui.mjs

package: daemon
	@rm -f "$(ZIP_OUT)"
	@chmod 755 module/bin/charged module/service.sh module/uninstall.sh module/action.sh probe_device.sh 2>/dev/null || true
	cd module && zip -r "../$(ZIP_OUT)" \
		META-INF module.prop customize.sh service.sh uninstall.sh action.sh \
		config.conf games.list bin/charged profiles webroot \
		-x "runtime/*" "*.tmp" "*.DS_Store"
	@ls -lh "$(ZIP_OUT)"

clean:
	rm -rf module/bin/charged "$(BUILD_EXEC_DIR)" build "$(ZIP_OUT)" SHA256SUMS.txt
