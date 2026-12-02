# Stage-0 inputs and compiler probes. Production java/install-java/test-java
# targets are added only when an executable and its runtime image exist.
JAVA_DIR := $(AUX_DIR)/java
JAVA_BUILD := $(abspath $(BUILD_DIR)/java)
JAVA_PROBES := $(REPO_ROOT)/src/engine/test/java-runtime/compiler-probes.py

# Explicit local source input: acquisition instructions and hash are documented
# in upstream-tests.md. Builds and tests do not download dependencies.
JAVA_LTP_ARCHIVE ?= $(JAVA_BUILD)/upstream-posix-inputs/ltp-b603b3a.tar.gz
.PHONY: test-java-upstream test-java-upstream-browser
test-java-upstream: aux-test-runner
	$(PYTHON) "$(REPO_ROOT)/src/engine/test/java-runtime/upstream-conformance.py" \
		--archive "$(JAVA_LTP_ARCHIVE)" --build-dir "$(JAVA_BUILD)/upstream-conformance" \
		--runner "$(abspath $(WASM_RUNNER))" --run

test-java-upstream-browser: test-java-upstream
	node "$(REPO_ROOT)/src/html-rt/test/guest-session/worker.cjs" \
		"$(REPO_ROOT)/build/html-rt/bash.html" "$(JAVA_BUILD)/upstream-conformance/browser.json"
	node "$(REPO_ROOT)/src/html-rt/test/offline-browser.cjs" \
		"$(REPO_ROOT)/build/html-rt/bash.html" --guest-session-only="$(JAVA_BUILD)/upstream-conformance/browser.json"

.PHONY: java-audit java-source java-source-package java-abi-probes test-java-abi
java-audit:
	$(PYTHON) "$(JAVA_DIR)/prepare.py" audit --build-dir "$(JAVA_BUILD)" --cc "$(CC)" --ld "$(WASM_LD)"

.PHONY: test-java-package-dso test-java-package-dso-browser
test-java-package-dso: libcrypto libncurses aux-test-runner
	$(WASM_RUNNER) --vfs-root "$(VFS_ROOT)" \
		--stage-file /tmp/package-crypto.so.wasm 644 "$(OPENSSL_BUILD)/libcrypto.so.wasm" \
		--stage-file /tmp/package-curses.so.wasm 644 "$(NCURSES_BUILD)/libncurses.so.wasm" \
		--stage-file /tmp/package-dso.wast 644 "$(REPO_ROOT)/src/vfs/root/test/system/java-runtime/package-dso.wast" \
		"$(VFS_ROOT)/usr/bin/bash" --norc -c '/bin/wast --verbose /tmp/package-dso.wast'

test-java-package-dso-browser: test-java-package-dso
	$(MAKE) -C "$(REPO_ROOT)/src/html-rt" bash-html
	node "$(REPO_ROOT)/src/html-rt/test/offline-browser.cjs" \
		"$(REPO_ROOT)/build/html-rt/bash.html" \
		--guest-session-only="$(REPO_ROOT)/src/vfs/root/test/system/java-runtime/package-dso.json"

.PHONY: test-java-late-tls test-java-late-tls-browser
test-java-late-tls: aux-test-runner
	$(PYTHON) "$(JAVA_DIR)/zero/late_tls.py" --build-dir "$(JAVA_BUILD)/late-tls" \
		--runner "$(abspath $(WASM_RUNNER))" --cc "$(CC)" --cxx "$(JAVA_ZERO_CXX)" --ld "$(WASM_LD)"

test-java-late-tls-browser: test-java-late-tls
	$(MAKE) -C "$(REPO_ROOT)/src/html-rt" bash-html
	node "$(REPO_ROOT)/src/html-rt/test/offline-browser.cjs" \
		"$(REPO_ROOT)/build/html-rt/bash.html" --guest-session-only="$(JAVA_BUILD)/late-tls/browser.json"

.PHONY: test-java-dso-profile test-java-dso-profile-browser
test-java-dso-profile: aux-test-runner
	$(MAKE) LIBC_PROFILE=shared-v1 install-libc
	$(PYTHON) "$(JAVA_DIR)/zero/dso_profile.py" --build-dir "$(JAVA_BUILD)/dso-profile" \
		--runner "$(abspath $(WASM_RUNNER))" --cc "$(CC)" --cxx "$(JAVA_ZERO_CXX)" --ld "$(WASM_LD)"

test-java-dso-profile-browser: test-java-dso-profile
	$(MAKE) java-command-package
	$(MAKE) -C "$(REPO_ROOT)/src/html-rt" embedding-package
	cd "$(REPO_ROOT)" && node src/html-rt/test/embedding.mjs \
		--java-exit-scope="$(JAVA_BUILD)/dso-profile/exit-scope"
	node "$(REPO_ROOT)/src/html-rt/test/embedding-browser.cjs" \
		"$(REPO_ROOT)/build/html-rt/embedding/embedding.html" --java-exit-scope="$(JAVA_BUILD)/dso-profile/exit-scope"
	node "$(REPO_ROOT)/src/html-rt/test/java-command-session.mjs" \
		"$(JAVA_COMMAND_PACKAGE)" --java-loader-unload="$(JAVA_BUILD)/dso-profile/cxx"
	node "$(REPO_ROOT)/src/html-rt/test/embedding-browser.cjs" \
		"$(JAVA_COMMAND_PACKAGE)/embedding.html" --java-command --java-loader-unload="$(JAVA_BUILD)/dso-profile/cxx"

java-source:
	$(PYTHON) "$(JAVA_DIR)/prepare.py" stage --build-dir "$(JAVA_BUILD)"

JAVA_SOURCE_PACKAGE := $(JAVA_BUILD)/waste-java-corresponding-source.tar.gz
java-source-package:
	$(PYTHON) "$(JAVA_DIR)/source_package.py" --output "$(JAVA_SOURCE_PACKAGE)" --check-reproducible

.PHONY: java-zero-source java-zero-configure java-zero-hotspot test-java-zero-bootstrap test-java-zero-signals test-java-zero-calendar test-java-zero-system test-java-zero-yield
JAVA_ZERO_BUILD := $(JAVA_DIR)/zero/build.py
JAVA_ZERO_JOBS ?= 2
JAVA_ZERO_CXX ?= clang++
java-zero-source:
	$(PYTHON) "$(JAVA_ZERO_BUILD)" stage --build-dir "$(JAVA_BUILD)"

java-zero-configure: java-ffi
	$(PYTHON) "$(JAVA_ZERO_BUILD)" configure --build-dir "$(JAVA_BUILD)" \
		--cc "$(CC)" --cxx "$(JAVA_ZERO_CXX)" --ld "$(WASM_LD)" --jobs "$(JAVA_ZERO_JOBS)"

java-zero-hotspot: java-ffi
	$(PYTHON) "$(JAVA_ZERO_BUILD)" hotspot --build-dir "$(JAVA_BUILD)" \
		--cc "$(CC)" --cxx "$(JAVA_ZERO_CXX)" --ld "$(WASM_LD)" --jobs "$(JAVA_ZERO_JOBS)"

.PHONY: java-zero-link-probe java-zero-image
java-zero-link-probe: java-ffi
	$(PYTHON) "$(JAVA_ZERO_BUILD)" link --build-dir "$(JAVA_BUILD)" \
		--cc "$(CC)" --cxx "$(JAVA_ZERO_CXX)" --ld "$(WASM_LD)" --jobs "$(JAVA_ZERO_JOBS)"

java-zero-image: java-zero-hotspot
	$(PYTHON) "$(JAVA_ZERO_BUILD)" image --build-dir "$(JAVA_BUILD)" \
		--cc "$(CC)" --cxx "$(JAVA_ZERO_CXX)" --ld "$(WASM_LD)" --jobs "$(JAVA_ZERO_JOBS)"

JAVA_PLANTUML_IMAGE := $(JAVA_BUILD)/zero/config/images/plantuml-jdk
JAVA_JLINK ?= $(shell command -v jlink)
.PHONY: java-zero-plantuml-image
java-zero-plantuml-image: java-zero-image
	$(PYTHON) "$(JAVA_DIR)/zero/plantuml_image.py" \
		--jlink "$(JAVA_JLINK)" \
		--module-path "$(JAVA_BUILD)/zero/config/images/jmods" \
		--work-dir "$(JAVA_BUILD)/zero/jlink-plantuml" \
		--output "$(JAVA_PLANTUML_IMAGE)"

JAVA_RUNTIME_PACKAGE := $(JAVA_BUILD)/runtime-package
.PHONY: java java-runtime-package install-java java-runtime-audit test-java test-java-javac test-java-processes test-java-graphviz test-java-stack-metrics test-java-classloader test-java-thread-semantics test-java-gc test-java-streams test-java-jars test-java-shutdown test-java-external-jni test-java-external-jni-browser
java: java-runtime-package
java-runtime-package: java-zero-image
	$(PYTHON) "$(JAVA_DIR)/package.py" \
		--image "$(JAVA_BUILD)/zero/config/images/jdk" \
		--launcher "$(JAVA_BUILD)/zero/config/jdk/bin/java.wasm" \
		--output "$(JAVA_RUNTIME_PACKAGE)"

# Runtime publication selects the pthread-capable shared-v1 libc profile.
install-java: java-runtime-package
	$(MAKE) LIBC_PROFILE=shared-v1 install-libc
	$(PYTHON) "$(REPO_ROOT)/src/html-rt/tools/vfs.py" install \
		--root "$(REPO_ROOT)/src/vfs" --component java --source "$(JAVA_RUNTIME_PACKAGE)"

java-runtime-audit: install-java
	$(PYTHON) "$(JAVA_DIR)/audit_runtime.py" \
		--package "$(JAVA_RUNTIME_PACKAGE)" --vfs-root "$(REPO_ROOT)/src/vfs" \
		--compiler-config "$(JAVA_BUILD)/zero/toolchain/compiler.json" \
		--build-dir "$(JAVA_BUILD)"

test-java-javac: install-java aux-test-runner
	$(PYTHON) "$(JAVA_DIR)/test_runtime.py" \
		--runner "$(abspath $(WASM_RUNNER))" --vfs-root "$(REPO_ROOT)/src/vfs" \
		--build-dir "$(JAVA_BUILD)/javac-tests" --javac-only

test-java: install-java aux-test-runner
	$(PYTHON) "$(JAVA_DIR)/test_runtime.py" \
		--runner "$(abspath $(WASM_RUNNER))" --vfs-root "$(REPO_ROOT)/src/vfs" \
		--build-dir "$(JAVA_BUILD)/runtime-tests"

.PHONY: test-java-file-heap test-java-command-file-heap-browser test-java-mapped-buffers test-java-command-mapped-buffers-browser
test-java-file-heap: install-java aux-test-runner
	$(PYTHON) "$(JAVA_DIR)/test_runtime.py" \
		--runner "$(abspath $(WASM_RUNNER))" --vfs-root "$(REPO_ROOT)/src/vfs" \
		--build-dir "$(JAVA_BUILD)/runtime-tests" --file-heap-only

test-java-command-file-heap-browser: java-command-package java-command-probe-classes
	node "$(REPO_ROOT)/src/html-rt/test/embedding-browser.cjs" \
		"$(JAVA_COMMAND_PACKAGE)/embedding.html" --java-command \
		--java-file-heap="$(JAVA_COMMAND_PROBE_CLASSES)"

test-java-mapped-buffers: install-java aux-test-runner
	$(PYTHON) "$(JAVA_DIR)/test_runtime.py" \
		--runner "$(abspath $(WASM_RUNNER))" --vfs-root "$(REPO_ROOT)/src/vfs" \
		--build-dir "$(JAVA_BUILD)/runtime-tests" --mapped-buffers-only

test-java-command-mapped-buffers-browser: java-command-package java-command-probe-classes
	node "$(REPO_ROOT)/src/html-rt/test/embedding-browser.cjs" \
		"$(JAVA_COMMAND_PACKAGE)/embedding.html" --java-command \
		--java-mapped-buffers="$(JAVA_COMMAND_PROBE_CLASSES)"

test-java-processes: install-java aux-test-runner
	$(PYTHON) "$(JAVA_DIR)/test_runtime.py" \
		--runner "$(abspath $(WASM_RUNNER))" --vfs-root "$(REPO_ROOT)/src/vfs" \
		--build-dir "$(JAVA_BUILD)/runtime-tests" --process-only

test-java-graphviz: install-java aux-test-runner
	$(PYTHON) "$(JAVA_DIR)/test_runtime.py" \
		--runner "$(abspath $(WASM_RUNNER))" --vfs-root "$(REPO_ROOT)/src/vfs" \
		--build-dir "$(JAVA_BUILD)/runtime-tests" --graphviz-only

test-java-stack-metrics: install-java aux-test-runner
	$(PYTHON) "$(JAVA_DIR)/test_runtime.py" \
		--runner "$(abspath $(WASM_RUNNER))" --vfs-root "$(REPO_ROOT)/src/vfs" \
		--build-dir "$(JAVA_BUILD)/runtime-tests" --stack-metrics-only

test-java-classloader: install-java aux-test-runner
	$(PYTHON) "$(JAVA_DIR)/test_runtime.py" \
		--runner "$(abspath $(WASM_RUNNER))" --vfs-root "$(REPO_ROOT)/src/vfs" \
		--build-dir "$(JAVA_BUILD)/runtime-tests" --classloader-only

test-java-thread-semantics: install-java aux-test-runner
	$(PYTHON) "$(JAVA_DIR)/test_runtime.py" \
		--runner "$(abspath $(WASM_RUNNER))" --vfs-root "$(REPO_ROOT)/src/vfs" \
		--build-dir "$(JAVA_BUILD)/runtime-tests" --thread-semantics-only

test-java-gc: install-java aux-test-runner
	$(PYTHON) "$(JAVA_DIR)/test_runtime.py" \
		--runner "$(abspath $(WASM_RUNNER))" --vfs-root "$(REPO_ROOT)/src/vfs" \
		--build-dir "$(JAVA_BUILD)/runtime-tests" --gc-only

test-java-streams: install-java aux-test-runner
	$(PYTHON) "$(JAVA_DIR)/test_runtime.py" \
		--runner "$(abspath $(WASM_RUNNER))" --vfs-root "$(REPO_ROOT)/src/vfs" \
		--build-dir "$(JAVA_BUILD)/runtime-tests" --stream-only

test-java-jars: install-java aux-test-runner
	$(PYTHON) "$(JAVA_DIR)/test_runtime.py" \
		--runner "$(abspath $(WASM_RUNNER))" --vfs-root "$(REPO_ROOT)/src/vfs" \
		--build-dir "$(JAVA_BUILD)/runtime-tests" --jar-only

.PHONY: test-java-jars-browser
test-java-jars-browser: test-java-jars
	$(MAKE) java-command-package
	node "$(REPO_ROOT)/src/html-rt/test/java-command-session.mjs" \
		"$(JAVA_COMMAND_PACKAGE)" --java-jars="$(JAVA_BUILD)/runtime-tests"
	node "$(REPO_ROOT)/src/html-rt/test/embedding-browser.cjs" \
		"$(JAVA_COMMAND_PACKAGE)/embedding.html" --java-command --java-jars="$(JAVA_BUILD)/runtime-tests"

test-java-shutdown: install-java aux-test-runner
	$(PYTHON) "$(JAVA_DIR)/test_runtime.py" \
		--runner "$(abspath $(WASM_RUNNER))" --vfs-root "$(REPO_ROOT)/src/vfs" \
		--build-dir "$(JAVA_BUILD)/runtime-tests" --shutdown-only

JAVA_EXTERNAL_JNI_DIR := $(JAVA_BUILD)/external-jni
JAVA_CLASSLOADER_UNLOAD_DIR := $(JAVA_BUILD)/classloader-unload
JAVA_CLASSLOADER_UNLOAD_CLASS := $(JAVA_CLASSLOADER_UNLOAD_DIR)/JavaClassLoaderUnloadProbe.class
JAVA_CLASSLOADER_UNLOAD_TARGET := $(JAVA_CLASSLOADER_UNLOAD_DIR)/java-unload-target.so.wasm
JAVA_CLASSLOADER_UNLOAD_RAW := $(JAVA_CLASSLOADER_UNLOAD_DIR)/java-unload-unadapted.so.wasm
$(JAVA_CLASSLOADER_UNLOAD_CLASS): $(REPO_ROOT)/src/vfs/root/test/aux/java/JavaClassLoaderUnloadProbe.java $(REPO_ROOT)/src/vfs/root/test/aux/java/JavaUnloadLibraryOwner.java
	mkdir -p "$(JAVA_CLASSLOADER_UNLOAD_DIR)"
	$(JAVA_BOOT_JAVAC) --release 21 -d "$(JAVA_CLASSLOADER_UNLOAD_DIR)" $^

$(JAVA_CLASSLOADER_UNLOAD_TARGET): $(REPO_ROOT)/src/engine/test/java-runtime/external-jni-unload.c java-zero-configure
	mkdir -p "$(JAVA_CLASSLOADER_UNLOAD_DIR)"
	$(PYTHON) "$(JAVA_DIR)/zero/compiler.py" "$(JAVA_BUILD)/zero/toolchain/compiler.json" cxx \
		-Wl,--shared -x c++ -std=c++17 -fno-exceptions -fno-rtti -O2 \
		-DWASTE_JNI_UNLOAD_TARGET "$<" -o "$@"

$(JAVA_CLASSLOADER_UNLOAD_RAW): $(REPO_ROOT)/src/engine/test/java-runtime/external-jni-unload.c
	mkdir -p "$(JAVA_CLASSLOADER_UNLOAD_DIR)"
	$(CC) --target=wasm32 -O2 -fPIC -matomics -mbulk-memory -nostdinc -nostdlib \
		-x c++ -std=c++17 -fno-exceptions -fno-rtti -DWASTE_JNI_UNLOAD_TARGET \
		-c "$<" -o "$(JAVA_CLASSLOADER_UNLOAD_DIR)/unadapted.o"
	$(WASM_LD) --shared --shared-memory --import-memory --import-table \
		--max-memory=4294967296 --allow-undefined --export=__wasm_call_ctors \
		"$(JAVA_CLASSLOADER_UNLOAD_DIR)/unadapted.o" -o "$@"

.PHONY: test-java-classloader-unload test-java-classloader-unload-browser
test-java-classloader-unload: aux-test-runner $(JAVA_CLASSLOADER_UNLOAD_TARGET) $(JAVA_CLASSLOADER_UNLOAD_RAW)
	$(PYTHON) "$(JAVA_DIR)/test_runtime.py" --runner "$(abspath $(WASM_RUNNER))" \
		--vfs-root "$(REPO_ROOT)/src/vfs" --build-dir "$(JAVA_BUILD)/classloader-unload-tests" \
		--classloader-unload-only --loader-unload="$(JAVA_CLASSLOADER_UNLOAD_DIR)"

test-java-classloader-unload-browser: java-command-package $(JAVA_CLASSLOADER_UNLOAD_TARGET) $(JAVA_CLASSLOADER_UNLOAD_RAW) $(JAVA_CLASSLOADER_UNLOAD_CLASS)
	node "$(REPO_ROOT)/src/html-rt/test/java-command-session.mjs" \
		"$(JAVA_COMMAND_PACKAGE)" --java-classloader-unload="$(JAVA_CLASSLOADER_UNLOAD_DIR)"
	node "$(REPO_ROOT)/src/html-rt/test/embedding-browser.cjs" \
		"$(JAVA_COMMAND_PACKAGE)/embedding.html" --java-command --java-classloader-unload="$(JAVA_CLASSLOADER_UNLOAD_DIR)"

JAVA_JNI_UNLOAD_SOURCE := $(REPO_ROOT)/src/engine/test/java-runtime/external-jni-unload.c
JAVA_JNI_UNLOAD_WASM := $(JAVA_EXTERNAL_JNI_DIR)/java-jni-unload.so.wasm
JAVA_JNI_UNLOAD_TARGET := $(JAVA_EXTERNAL_JNI_DIR)/java-unload-target.so.wasm
JAVA_JNI_UNLOAD_CLASS := $(JAVA_EXTERNAL_JNI_DIR)/JavaLoaderUnloadProbe.class
JAVA_JNI_UNLOAD_FLAGS := --target=wasm32 -O2 -std=c11 -Wall -Wextra -Werror \
	-ffreestanding -fno-builtin -fno-stack-protector -fPIC -matomics -mbulk-memory -nostdinc -nostdlib
$(JAVA_JNI_UNLOAD_WASM): $(JAVA_JNI_UNLOAD_SOURCE)
	mkdir -p "$(JAVA_EXTERNAL_JNI_DIR)"
	$(CC) $(JAVA_JNI_UNLOAD_FLAGS) -c "$<" -o "$(JAVA_EXTERNAL_JNI_DIR)/jni-unload.o"
	$(WASM_LD) --shared --shared-memory --import-memory --import-table \
		--max-memory=4294967296 --allow-undefined \
		--export=Java_JavaLoaderUnloadProbe_openTarget --export=Java_JavaLoaderUnloadProbe_closeTarget \
		--export=Java_JavaLoaderUnloadProbe_targetValue "$(JAVA_EXTERNAL_JNI_DIR)/jni-unload.o" -o "$@"

$(JAVA_JNI_UNLOAD_TARGET): $(JAVA_JNI_UNLOAD_SOURCE) $(REPO_ROOT)/src/aux/libc/waste-dso-crt.c
	mkdir -p "$(JAVA_EXTERNAL_JNI_DIR)"
	$(CC) $(JAVA_JNI_UNLOAD_FLAGS) -DWASTE_JNI_UNLOAD_TARGET -c "$<" -o "$(JAVA_EXTERNAL_JNI_DIR)/jni-unload-target.o"
	$(CC) $(JAVA_JNI_UNLOAD_FLAGS) -c "$(REPO_ROOT)/src/aux/libc/waste-dso-crt.c" -o "$(JAVA_EXTERNAL_JNI_DIR)/dso-crt.o"
	$(WASM_LD) --shared --shared-memory --import-memory --import-table \
		--max-memory=4294967296 --allow-undefined --export=__wasm_call_ctors --export=__wasm_call_dtors \
		--export=loader_unload_value "$(JAVA_EXTERNAL_JNI_DIR)/jni-unload-target.o" \
		"$(JAVA_EXTERNAL_JNI_DIR)/dso-crt.o" -o "$@"

$(JAVA_JNI_UNLOAD_CLASS): $(REPO_ROOT)/src/vfs/root/test/aux/java/JavaLoaderUnloadProbe.java
	mkdir -p "$(JAVA_EXTERNAL_JNI_DIR)"
	$(JAVA_BOOT_JAVAC) --release 21 -d "$(JAVA_EXTERNAL_JNI_DIR)" "$<"

JAVA_DEP_UNLOAD_DIR := $(JAVA_BUILD)/dependency-unload
JAVA_DEP_UNLOAD_PROVIDER := $(JAVA_DEP_UNLOAD_DIR)/java-unload-provider.so.wasm
JAVA_DEP_UNLOAD_TARGET := $(JAVA_DEP_UNLOAD_DIR)/java-unload-target.so.wasm
JAVA_DEP_UNLOAD_CONTROLLER := $(JAVA_DEP_UNLOAD_DIR)/java-jni-unload.so.wasm
JAVA_DEP_UNLOAD_CLASS := $(JAVA_DEP_UNLOAD_DIR)/JavaLoaderUnloadProbe.class

$(JAVA_DEP_UNLOAD_PROVIDER) $(JAVA_DEP_UNLOAD_TARGET) $(JAVA_DEP_UNLOAD_CONTROLLER) &: $(JAVA_JNI_UNLOAD_SOURCE) $(JAVA_DIR)/zero/dependency_unload.py java-zero-configure
	$(PYTHON) "$(JAVA_DIR)/zero/dependency_unload.py" \
		--config "$(JAVA_BUILD)/zero/toolchain/compiler.json" --output "$(JAVA_DEP_UNLOAD_DIR)"

$(JAVA_DEP_UNLOAD_CLASS): $(REPO_ROOT)/src/vfs/root/test/aux/java/JavaLoaderUnloadProbe.java
	mkdir -p "$(@D)"
	$(JAVA_BOOT_JAVAC) --release 21 -d "$(@D)" "$<"

.PHONY: test-java-loader-dependency-unload test-java-loader-dependency-unload-browser
test-java-loader-dependency-unload: install-java aux-test-runner $(JAVA_DEP_UNLOAD_PROVIDER) $(JAVA_DEP_UNLOAD_TARGET) $(JAVA_DEP_UNLOAD_CONTROLLER) $(JAVA_DEP_UNLOAD_CLASS)
	$(PYTHON) "$(JAVA_DIR)/test_runtime.py" --runner "$(abspath $(WASM_RUNNER))" \
		--vfs-root "$(REPO_ROOT)/src/vfs" --build-dir "$(JAVA_BUILD)/dependency-unload-tests" \
		--loader-unload-only --loader-dependencies --loader-unload="$(JAVA_DEP_UNLOAD_DIR)"

test-java-loader-dependency-unload-browser: java-command-package $(JAVA_DEP_UNLOAD_PROVIDER) $(JAVA_DEP_UNLOAD_TARGET) $(JAVA_DEP_UNLOAD_CONTROLLER) $(JAVA_DEP_UNLOAD_CLASS)
	node "$(REPO_ROOT)/src/html-rt/test/java-command-session.mjs" \
		"$(JAVA_COMMAND_PACKAGE)" --java-loader-dependency-unload="$(JAVA_DEP_UNLOAD_DIR)"
	node "$(REPO_ROOT)/src/html-rt/test/embedding-browser.cjs" \
		"$(JAVA_COMMAND_PACKAGE)/embedding.html" --java-command --java-loader-dependency-unload="$(JAVA_DEP_UNLOAD_DIR)"

.PHONY: test-java-loader-unload test-java-loader-unload-browser
test-java-loader-unload: install-java aux-test-runner $(JAVA_JNI_UNLOAD_WASM) $(JAVA_JNI_UNLOAD_TARGET)
	$(PYTHON) "$(JAVA_DIR)/test_runtime.py" --runner "$(abspath $(WASM_RUNNER))" \
		--vfs-root "$(REPO_ROOT)/src/vfs" --build-dir "$(JAVA_BUILD)/loader-unload-tests" \
		--loader-unload-only --loader-unload="$(JAVA_EXTERNAL_JNI_DIR)"

test-java-loader-unload-browser: java-command-package $(JAVA_JNI_UNLOAD_WASM) $(JAVA_JNI_UNLOAD_TARGET) $(JAVA_JNI_UNLOAD_CLASS)
	node "$(REPO_ROOT)/src/html-rt/test/java-command-session.mjs" \
		"$(JAVA_COMMAND_PACKAGE)" --java-loader-unload="$(JAVA_EXTERNAL_JNI_DIR)"
	node "$(REPO_ROOT)/src/html-rt/test/embedding-browser.cjs" \
		"$(JAVA_COMMAND_PACKAGE)/embedding.html" --java-command --java-loader-unload="$(JAVA_EXTERNAL_JNI_DIR)"

JAVA_COMMAND_PROBE_CLASSES := $(JAVA_BUILD)/runtime-tests/classes
JAVA_EXTERNAL_JNI_WASM := $(JAVA_EXTERNAL_JNI_DIR)/java-external-jni.so.wasm
JAVA_EXTERNAL_JNI_SOURCE := $(REPO_ROOT)/src/engine/test/java-runtime/external-jni.c
JAVA_EXTERNAL_JNI_LOADER := $(REPO_ROOT)/src/engine/test/java-runtime/external-jni-loader.h
JAVA_DEPENDENT_JNI_WASM := $(JAVA_EXTERNAL_JNI_DIR)/java-dependent-jni.so.wasm
JAVA_SCOPE_JNI_WASM := $(JAVA_EXTERNAL_JNI_DIR)/java-scope-jni.so.wasm
JAVA_JNI_PROVIDER_WASM := $(JAVA_EXTERNAL_JNI_DIR)/java-loader-provider.so.wasm
JAVA_EXTERNAL_JNI_CLASS := $(JAVA_EXTERNAL_JNI_DIR)/JavaExternalJniProbe.class
JAVA_JNI_BLOCKED_GC_CLASS := $(JAVA_EXTERNAL_JNI_DIR)/JavaJniBlockedGcProbe.class
$(JAVA_EXTERNAL_JNI_CLASS): $(REPO_ROOT)/src/vfs/root/test/aux/java/JavaExternalJniProbe.java
	mkdir -p "$(JAVA_EXTERNAL_JNI_DIR)"
	$(JAVA_BOOT_JAVAC) --release 21 -d "$(JAVA_EXTERNAL_JNI_DIR)" "$<"

$(JAVA_EXTERNAL_JNI_WASM): $(JAVA_EXTERNAL_JNI_SOURCE) $(JAVA_EXTERNAL_JNI_LOADER)
	mkdir -p "$(JAVA_EXTERNAL_JNI_DIR)"
	$(CC) --target=wasm32 -O2 -std=c11 -Wall -Wextra -Werror \
		-ffreestanding -fno-builtin -fno-stack-protector -fPIC -matomics -mbulk-memory \
		-nostdinc -nostdlib \
		-c "$<" -o "$(JAVA_EXTERNAL_JNI_DIR)/external-jni.o"
	$(WASM_LD) --shared --shared-memory --import-memory --import-table \
		--max-memory=4294967296 --allow-undefined \
		--export=Java_JavaExternalJniProbe_value \
		--export=Java_JavaExternalJniProbe_constructorRuns --export=__wasm_call_ctors \
		--export=Java_JavaJniBlockedGcProbe_hold \
		--export=Java_JavaJniBlockedGcProbe_handles \
		--export=Java_JavaJniBlockedGcProbe_nested \
		--export=Java_JavaJniBlockedGcProbe_nativeParked \
		--export=Java_JavaJniBlockedGcProbe_releaseNative \
		"$(JAVA_EXTERNAL_JNI_DIR)/external-jni.o" -o "$@"

$(JAVA_DEPENDENT_JNI_WASM): $(JAVA_EXTERNAL_JNI_SOURCE) $(JAVA_EXTERNAL_JNI_LOADER)
	mkdir -p "$(JAVA_EXTERNAL_JNI_DIR)"
	$(CC) --target=wasm32 -O2 -std=c11 -Wall -Wextra -Werror \
		-ffreestanding -fno-builtin -fno-stack-protector -fPIC -matomics -mbulk-memory \
		-nostdinc -nostdlib -DWASTE_JNI_DEPENDENT \
		-c "$<" -o "$(JAVA_EXTERNAL_JNI_DIR)/dependent-jni.o"
	$(WASM_LD) --shared --shared-memory --import-memory --import-table \
		--max-memory=4294967296 --allow-undefined --export=__wasm_call_ctors \
		--export=Java_JavaExternalJniProbe_value --export=Java_JavaExternalJniProbe_constructorRuns \
		--export=Java_JavaExternalJniProbe_parentRuns \
		"$(JAVA_EXTERNAL_JNI_DIR)/dependent-jni.o" -o "$@"

$(JAVA_SCOPE_JNI_WASM): $(JAVA_EXTERNAL_JNI_SOURCE) $(JAVA_EXTERNAL_JNI_LOADER)
	mkdir -p "$(JAVA_EXTERNAL_JNI_DIR)"
	$(CC) --target=wasm32 -O2 -std=c11 -Wall -Wextra -Werror \
		-ffreestanding -fno-builtin -fno-stack-protector -fPIC -matomics -mbulk-memory \
		-nostdinc -nostdlib -DWASTE_JNI_DEPENDENT -DWASTE_JNI_SCOPE \
		-c "$<" -o "$(JAVA_EXTERNAL_JNI_DIR)/scope-jni.o"
	$(WASM_LD) --shared --shared-memory --import-memory --import-table \
		--max-memory=4294967296 --allow-undefined --export=__wasm_call_ctors \
		"$(JAVA_EXTERNAL_JNI_DIR)/scope-jni.o" -o "$@"

$(JAVA_JNI_PROVIDER_WASM): $(REPO_ROOT)/src/engine/test/java-runtime/external-jni-provider.c $(JAVA_EXTERNAL_JNI_LOADER)
	mkdir -p "$(JAVA_EXTERNAL_JNI_DIR)"
	$(CC) --target=wasm32 -O2 -std=c11 -Wall -Wextra -Werror \
		-ffreestanding -fno-builtin -fno-stack-protector -fPIC -matomics -mbulk-memory \
		-nostdinc -nostdlib -c "$<" -o "$(JAVA_EXTERNAL_JNI_DIR)/jni-provider.o"
	$(WASM_LD) --shared --shared-memory --import-memory --import-table \
		--max-memory=4294967296 --allow-undefined --export=__wasm_call_ctors \
		--export=loader_provider_runs --export=loader_provider_value \
		--export=Java_JavaExternalJniProbe_value --export=Java_JavaExternalJniProbe_constructorRuns \
		"$(JAVA_EXTERNAL_JNI_DIR)/jni-provider.o" -o "$@"

$(JAVA_JNI_BLOCKED_GC_CLASS): $(REPO_ROOT)/src/vfs/root/test/aux/java/JavaJniBlockedGcProbe.java
	mkdir -p "$(JAVA_EXTERNAL_JNI_DIR)"
	$(JAVA_BOOT_JAVAC) --release 21 -d "$(JAVA_EXTERNAL_JNI_DIR)" "$<"

test-java-external-jni: install-java aux-test-runner $(JAVA_EXTERNAL_JNI_WASM) $(JAVA_DEPENDENT_JNI_WASM) $(JAVA_SCOPE_JNI_WASM) $(JAVA_JNI_PROVIDER_WASM)
	$(PYTHON) "$(JAVA_DIR)/test_runtime.py" \
		--runner "$(abspath $(WASM_RUNNER))" --vfs-root "$(REPO_ROOT)/src/vfs" \
		--build-dir "$(JAVA_BUILD)/runtime-tests" --external-jni-only \
		--external-jni "$(JAVA_EXTERNAL_JNI_WASM)"

test-java-external-jni-browser: java-command-package $(JAVA_EXTERNAL_JNI_WASM) $(JAVA_DEPENDENT_JNI_WASM) $(JAVA_SCOPE_JNI_WASM) $(JAVA_JNI_PROVIDER_WASM) $(JAVA_EXTERNAL_JNI_CLASS) $(JAVA_JNI_BLOCKED_GC_CLASS)
	node "$(REPO_ROOT)/src/html-rt/test/java-command-session.mjs" \
		"$(JAVA_COMMAND_PACKAGE)" --java-external-jni="$(JAVA_EXTERNAL_JNI_DIR)"
	node "$(REPO_ROOT)/src/html-rt/test/embedding-browser.cjs" \
		"$(JAVA_COMMAND_PACKAGE)/embedding.html" --java-command \
		--java-external-jni="$(JAVA_EXTERNAL_JNI_DIR)"

JAVA_EXTERNAL_JNI_FAULT_SOURCE := $(REPO_ROOT)/src/engine/test/java-runtime/external-jni-fault.c
JAVA_EXTERNAL_JNI_FAULT_WASM := $(JAVA_BUILD)/external-jni/java-external-jni-fault.so.wasm
JAVA_EXTERNAL_JNI_FAULT_CLASS := $(JAVA_COMMAND_PROBE_CLASSES)/JavaExternalJniFaultProbe.class
$(JAVA_EXTERNAL_JNI_FAULT_CLASS): $(REPO_ROOT)/src/vfs/root/test/aux/java/JavaExternalJniFaultProbe.java
	mkdir -p "$(JAVA_COMMAND_PROBE_CLASSES)"
	$(JAVA_BOOT_JAVAC) --release 21 -d "$(JAVA_COMMAND_PROBE_CLASSES)" "$<"

$(JAVA_EXTERNAL_JNI_FAULT_WASM): $(JAVA_EXTERNAL_JNI_FAULT_SOURCE)
	mkdir -p "$(JAVA_BUILD)/external-jni"
	$(CC) --target=wasm32 -O2 -std=c11 -Wall -Wextra -Werror \
		-ffreestanding -fno-builtin -fno-stack-protector -fPIC -matomics -mbulk-memory \
		-isystem "$(REPO_ROOT)/src/vfs/usr/include" \
		-isystem "$(REPO_ROOT)/src/vfs/usr/lib/waste/cc/include" \
		-nostdinc -nostdlib -c "$<" -o "$(JAVA_BUILD)/external-jni/external-jni-fault.o"
	$(WASM_LD) --shared --shared-memory --import-memory --import-table \
		--max-memory=4294967296 --allow-undefined \
		--export=Java_JavaExternalJniFaultProbe_crash \
		--export=Java_JavaExternalJniFaultProbe_fault \
		"$(JAVA_BUILD)/external-jni/external-jni-fault.o" -o "$@"

test-java-fault-jni-browser: java-command-package $(JAVA_EXTERNAL_JNI_FAULT_WASM) $(JAVA_EXTERNAL_JNI_FAULT_CLASS)
	node "$(REPO_ROOT)/src/html-rt/test/embedding-browser.cjs" \
		"$(JAVA_COMMAND_PACKAGE)/embedding.html" --java-command \
		--java-fault-jni="$(JAVA_BUILD)/external-jni" \
		--java-fault-class="$(JAVA_COMMAND_PROBE_CLASSES)"

.PHONY: test-java-fault-containment test-java-fault-containment-browser test-java-fault-containment-native
.PHONY: test-java-fault-containment-native-embedding
.PHONY: java-fault-containment-audit
java-fault-containment-audit:
	$(PYTHON) "$(JAVA_DIR)/audit_failures.py" --build-dir "$(JAVA_BUILD)" \
		--package "$(JAVA_COMMAND_PACKAGE)" --cc "$(CC)" --ld "$(WASM_LD)"

test-java-fault-containment-native-embedding: java-command-package $(JAVA_EXTERNAL_JNI_FAULT_WASM) $(JAVA_EXTERNAL_JNI_FAULT_CLASS)
	$(MAKE) -C "$(REPO_ROOT)/src/cli-rt" ../../build/cli-rt/java-containment-sanitize
	ASAN_OPTIONS=detect_leaks=0:halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1 \
		$(PYTHON) "$(JAVA_DIR)/test_native_embedding.py" \
		--runner "$(REPO_ROOT)/build/cli-rt/java-containment-sanitize" \
		--package "$(JAVA_COMMAND_PACKAGE)" --class-file "$(JAVA_EXTERNAL_JNI_FAULT_CLASS)" \
		--library "$(JAVA_EXTERNAL_JNI_FAULT_WASM)" --build-dir "$(JAVA_BUILD)/native-embedding-fault-tests"
test-java: $(JAVA_EXTERNAL_JNI_FAULT_WASM)
test-java-fault-containment-native: install-java aux-test-runner $(JAVA_EXTERNAL_JNI_FAULT_WASM)
	$(PYTHON) "$(JAVA_DIR)/test_runtime.py" \
		--runner "$(abspath $(WASM_RUNNER))" --vfs-root "$(REPO_ROOT)/src/vfs" \
		--build-dir "$(JAVA_BUILD)/fault-native-tests" --faults-only \
		--fault-library "$(JAVA_EXTERNAL_JNI_FAULT_WASM)"

test-java-fault-containment: java-command-package java-command-probe-classes $(JAVA_EXTERNAL_JNI_FAULT_WASM) $(JAVA_EXTERNAL_JNI_FAULT_CLASS)
	node "$(REPO_ROOT)/src/html-rt/test/java-command-session.mjs" \
		"$(JAVA_COMMAND_PACKAGE)" --java-fault-containment="$(JAVA_BUILD)"

test-java-fault-containment-browser: java-command-package java-command-probe-classes $(JAVA_EXTERNAL_JNI_FAULT_WASM) $(JAVA_EXTERNAL_JNI_FAULT_CLASS)
	node "$(REPO_ROOT)/src/html-rt/test/embedding-browser.cjs" \
		"$(JAVA_COMMAND_PACKAGE)/embedding.html" --java-command \
		--java-fault-containment="$(JAVA_BUILD)"

test-java-timeout-browser: java-command-package java-command-probe-classes
	node "$(REPO_ROOT)/src/html-rt/test/embedding-browser.cjs" \
		"$(JAVA_COMMAND_PACKAGE)/embedding.html" --java-command \
		--java-timeout="$(JAVA_COMMAND_PROBE_CLASSES)"

test-java-host-limit-browser: java-command-package java-command-probe-classes
	node "$(REPO_ROOT)/src/html-rt/test/embedding-browser.cjs" \
		"$(JAVA_COMMAND_PACKAGE)/embedding.html" --java-command \
		--java-output-limit="$(JAVA_COMMAND_PROBE_CLASSES)"

test-java-memory-limit-browser: java-command-package java-command-probe-classes
	node "$(REPO_ROOT)/src/html-rt/test/embedding-browser.cjs" \
		"$(JAVA_COMMAND_PACKAGE)/embedding.html" --java-command \
		--java-memory-limit="$(JAVA_COMMAND_PROBE_CLASSES)"

.PHONY: test-java-thread-limit test-java-thread-limit-browser
test-java-thread-limit: java-command-package java-command-probe-classes
	node "$(REPO_ROOT)/src/html-rt/test/java-command-session.mjs" \
		"$(JAVA_COMMAND_PACKAGE)" --java-thread-limit="$(JAVA_COMMAND_PROBE_CLASSES)"

test-java-thread-limit-browser: java-command-package java-command-probe-classes
	node "$(REPO_ROOT)/src/html-rt/test/embedding-browser.cjs" \
		"$(JAVA_COMMAND_PACKAGE)/embedding.html" --java-command \
		--java-thread-limit="$(JAVA_COMMAND_PROBE_CLASSES)"

JAVA_PLANTUML_RUNTIME_PACKAGE := $(JAVA_BUILD)/runtime-package-plantuml
.PHONY: java-plantuml-runtime-package install-java-plantuml test-java-plantuml
java-plantuml-runtime-package: java-zero-plantuml-image
	$(PYTHON) "$(JAVA_DIR)/package.py" \
		--image "$(JAVA_PLANTUML_IMAGE)" \
		--launcher "$(JAVA_BUILD)/zero/config/jdk/bin/java.wasm" \
		--output "$(JAVA_PLANTUML_RUNTIME_PACKAGE)"

install-java-plantuml: java-plantuml-runtime-package
	$(MAKE) LIBC_PROFILE=shared-v1 install-libc
	flock "$(BUILD_DIR)/.vfs-install.lock" $(PYTHON) "$(REPO_ROOT)/src/html-rt/tools/vfs.py" install \
		--root "$(REPO_ROOT)/src/vfs" --component java --source "$(JAVA_PLANTUML_RUNTIME_PACKAGE)"

test-java-plantuml: install-java-plantuml install-plantuml aux-test-runner
	$(PYTHON) "$(JAVA_DIR)/test_runtime.py" \
		--runner "$(abspath $(WASM_RUNNER))" --vfs-root "$(REPO_ROOT)/src/vfs" \
		--build-dir "$(JAVA_BUILD)/runtime-tests-plantuml"
	$(PYTHON) "$(AUX_DIR)/plantuml/test_runtime.py" \
		--runner "$(abspath $(WASM_RUNNER))" --vfs-root "$(REPO_ROOT)/src/vfs" \
		--plantuml-jar "$(BUILD_DIR)/plantuml/plantuml.jar" \
		--build-dir "$(BUILD_DIR)/plantuml/test-compact-java"

JAVA_BUDGET := $(JAVA_DIR)/budget.py
JAVA_FULL_PAGE := $(REPO_ROOT)/build/html-rt/bash.html
JAVA_PLANTUML_PAGE := $(REPO_ROOT)/build/html-rt/bash-java-plantuml.html
.PHONY: java-html java-plantuml-html java-budget java-plantuml-budget java-command-package test-java-command test-java-command-browser test-java-command-gc test-java-command-gc-browser test-java-command-threads test-java-command-threads-browser test-java-command-classloader test-java-command-classloader-browser test-java-command-streams test-java-command-streams-browser test-java-processes-browser test-java-shutdown-browser test-java-fault-jni-browser test-java-timeout-browser test-java-host-limit-browser test-java-memory-limit-browser
java-html: install-java
	$(MAKE) install-plantuml
	$(MAKE) -C "$(REPO_ROOT)/src/html-rt" bash-html

java-plantuml-html: install-java-plantuml
	$(MAKE) install-plantuml
	$(MAKE) -C "$(REPO_ROOT)/src/html-rt" wast-browser
	bash "$(REPO_ROOT)/src/html-rt/tools/build.sh" bash \
		--wasm "$(REPO_ROOT)/build/html-rt/waste-wast.wasm" \
		--vfs-root "$(REPO_ROOT)/src/vfs" --output "$(JAVA_PLANTUML_PAGE)"

java-budget: java-runtime-package
	$(MAKE) java-html
	$(PYTHON) "$(JAVA_BUDGET)" --profile full \
		--runtime-package "$(JAVA_RUNTIME_PACKAGE)" --page "$(JAVA_FULL_PAGE)" \
		--output "$(JAVA_BUILD)/budget-full.json"

java-plantuml-budget: java-plantuml-runtime-package
	$(MAKE) java-plantuml-html
	$(PYTHON) "$(JAVA_BUDGET)" --profile plantuml \
		--runtime-package "$(JAVA_PLANTUML_RUNTIME_PACKAGE)" --page "$(JAVA_PLANTUML_PAGE)" \
		--output "$(JAVA_BUILD)/budget-plantuml.json"

JAVA_COMMAND_VFS := $(JAVA_BUILD)/command-vfs
JAVA_COMMAND_PACKAGE := $(REPO_ROOT)/build/html-rt/embedding-java
java-command-package: java-plantuml-runtime-package
	$(PYTHON) "$(JAVA_DIR)/stage_command_vfs.py" \
		--runtime-package "$(JAVA_PLANTUML_RUNTIME_PACKAGE)" --output "$(JAVA_COMMAND_VFS)"
	$(MAKE) -C "$(REPO_ROOT)/src/html-rt" embedding
	node "$(REPO_ROOT)/src/html-rt/tools/package-embedding.mjs" \
		--build="$(REPO_ROOT)/build/html-rt" --vfs-root="$(JAVA_COMMAND_VFS)" \
		--output="$(JAVA_COMMAND_PACKAGE)" --tools=java

test-java-command: java-command-package
	node "$(REPO_ROOT)/src/html-rt/test/java-command-session.mjs" "$(JAVA_COMMAND_PACKAGE)"

test-java-command-browser: java-command-package
	node "$(REPO_ROOT)/src/html-rt/test/embedding-browser.cjs" \
		"$(JAVA_COMMAND_PACKAGE)/embedding.html" --java-command

test-java-processes-browser: java-command-package java-command-probe-classes
	node "$(REPO_ROOT)/src/html-rt/test/embedding-browser.cjs" \
		"$(JAVA_COMMAND_PACKAGE)/embedding.html" --java-command \
		--java-processes="$(JAVA_COMMAND_PROBE_CLASSES)"

test-java-shutdown-browser: java-command-package java-command-probe-classes
	node "$(REPO_ROOT)/src/html-rt/test/embedding-browser.cjs" \
		"$(JAVA_COMMAND_PACKAGE)/embedding.html" --java-command \
		--java-shutdown="$(JAVA_COMMAND_PROBE_CLASSES)"

JAVA_GC_PROBE_SOURCE := $(REPO_ROOT)/src/vfs/root/test/aux/java/JavaGcThreadProbe.java
JAVA_THREAD_SEMANTICS_SOURCE := $(REPO_ROOT)/src/vfs/root/test/aux/java/JavaThreadSemanticsProbe.java
JAVA_CLASSLOADER_PROBE_SOURCE := $(REPO_ROOT)/src/vfs/root/test/aux/java/JavaClassLoaderRaceProbe.java
JAVA_CLASSLOADER_TARGET_SOURCE := $(REPO_ROOT)/src/vfs/root/test/aux/java/JavaClassLoaderRaceTarget.java
JAVA_STREAM_PROBE_SOURCE := $(REPO_ROOT)/src/vfs/root/test/aux/java/JavaStreamEncodingProbe.java
JAVA_PROCESS_PROBE_SOURCE := $(REPO_ROOT)/src/vfs/root/test/aux/java/JavaProcessBuilderProbe.java
JAVA_SHUTDOWN_PROBE_SOURCE := $(REPO_ROOT)/src/vfs/root/test/aux/java/JavaShutdownProbe.java
JAVA_TIMEOUT_PROBE_SOURCE := $(REPO_ROOT)/src/vfs/root/test/aux/java/JavaTimeoutProbe.java
JAVA_OUTPUT_LIMIT_PROBE_SOURCE := $(REPO_ROOT)/src/vfs/root/test/aux/java/JavaOutputLimitProbe.java
JAVA_MEMORY_LIMIT_PROBE_SOURCE := $(REPO_ROOT)/src/vfs/root/test/aux/java/JavaMemoryLimitProbe.java
JAVA_THREAD_LIMIT_PROBE_SOURCE := $(REPO_ROOT)/src/vfs/root/test/aux/java/JavaThreadLimitProbe.java
JAVA_BOOT_JAVAC ?= $(if $(WASTE_JAVA_BOOT_JDK),$(WASTE_JAVA_BOOT_JDK)/bin/javac,javac)
.PHONY: java-command-probe-classes
java-command-probe-classes:
	mkdir -p "$(JAVA_COMMAND_PROBE_CLASSES)"
	$(JAVA_BOOT_JAVAC) --release 21 -d "$(JAVA_COMMAND_PROBE_CLASSES)" \
		"$(REPO_ROOT)/src/vfs/root/test/aux/java/JavaGcPressureProbe.java" \
		"$(REPO_ROOT)/src/vfs/root/test/aux/java/JavaMappedBufferProbe.java" \
		"$(REPO_ROOT)/src/vfs/root/test/aux/java/JavaHostFailureProbe.java" \
		"$(JAVA_GC_PROBE_SOURCE)" "$(JAVA_THREAD_SEMANTICS_SOURCE)" \
		"$(JAVA_CLASSLOADER_PROBE_SOURCE)" "$(JAVA_CLASSLOADER_TARGET_SOURCE)" \
		"$(JAVA_PROCESS_PROBE_SOURCE)" "$(JAVA_STREAM_PROBE_SOURCE)" \
		"$(JAVA_SHUTDOWN_PROBE_SOURCE)" "$(JAVA_TIMEOUT_PROBE_SOURCE)" \
		"$(JAVA_OUTPUT_LIMIT_PROBE_SOURCE)" "$(JAVA_MEMORY_LIMIT_PROBE_SOURCE)" \
		"$(JAVA_THREAD_LIMIT_PROBE_SOURCE)"

test-java-command-gc: java-command-package java-command-probe-classes
	node "$(REPO_ROOT)/src/html-rt/test/java-command-session.mjs" \
		"$(JAVA_COMMAND_PACKAGE)" --java-gc-thread="$(JAVA_COMMAND_PROBE_CLASSES)"

test-java-command-gc-browser: java-command-package java-command-probe-classes
	node "$(REPO_ROOT)/src/html-rt/test/embedding-browser.cjs" \
		"$(JAVA_COMMAND_PACKAGE)/embedding.html" --java-command \
		--java-gc-thread="$(JAVA_COMMAND_PROBE_CLASSES)"

test-java-command-threads: java-command-package java-command-probe-classes
	node "$(REPO_ROOT)/src/html-rt/test/java-command-session.mjs" \
		"$(JAVA_COMMAND_PACKAGE)" --java-thread-semantics="$(JAVA_COMMAND_PROBE_CLASSES)"

test-java-command-threads-browser: java-command-package java-command-probe-classes
	node "$(REPO_ROOT)/src/html-rt/test/embedding-browser.cjs" \
		"$(JAVA_COMMAND_PACKAGE)/embedding.html" --java-command \
		--java-thread-semantics="$(JAVA_COMMAND_PROBE_CLASSES)"

test-java-command-classloader: java-command-package java-command-probe-classes
	node "$(REPO_ROOT)/src/html-rt/test/java-command-session.mjs" \
		"$(JAVA_COMMAND_PACKAGE)" --java-classloader="$(JAVA_COMMAND_PROBE_CLASSES)"

test-java-command-classloader-browser: java-command-package java-command-probe-classes
	node "$(REPO_ROOT)/src/html-rt/test/embedding-browser.cjs" \
		"$(JAVA_COMMAND_PACKAGE)/embedding.html" --java-command \
		--java-classloader="$(JAVA_COMMAND_PROBE_CLASSES)"

test-java-command-streams: java-command-package java-command-probe-classes
	node "$(REPO_ROOT)/src/html-rt/test/java-command-session.mjs" \
		"$(JAVA_COMMAND_PACKAGE)" --java-streams="$(JAVA_COMMAND_PROBE_CLASSES)"

test-java-command-streams-browser: java-command-package java-command-probe-classes
	node "$(REPO_ROOT)/src/html-rt/test/embedding-browser.cjs" \
		"$(JAVA_COMMAND_PACKAGE)/embedding.html" --java-command \
		--java-streams="$(JAVA_COMMAND_PROBE_CLASSES)"

test-java-zero-bootstrap: aux-test-runner java-ffi
	$(PYTHON) "$(JAVA_ZERO_BUILD)" probes --build-dir "$(JAVA_BUILD)" \
		--cc "$(CC)" --cxx "$(JAVA_ZERO_CXX)" --ld "$(WASM_LD)" --jobs "$(JAVA_ZERO_JOBS)" \
		--runner "$(abspath $(WASM_RUNNER))"

test-java-zero-signals: aux-test-runner java-ffi
	$(PYTHON) "$(JAVA_ZERO_BUILD)" signals --build-dir "$(JAVA_BUILD)" \
		--cc "$(CC)" --cxx "$(JAVA_ZERO_CXX)" --ld "$(WASM_LD)" --jobs "$(JAVA_ZERO_JOBS)" \
		--runner "$(abspath $(WASM_RUNNER))"

test-java-zero-calendar: aux-test-runner java-ffi
	$(PYTHON) "$(JAVA_ZERO_BUILD)" calendar --build-dir "$(JAVA_BUILD)" \
		--cc "$(CC)" --cxx "$(JAVA_ZERO_CXX)" --ld "$(WASM_LD)" --jobs "$(JAVA_ZERO_JOBS)" \
		--runner "$(abspath $(WASM_RUNNER))"

test-java-zero-system: aux-test-runner java-ffi
	$(PYTHON) "$(JAVA_ZERO_BUILD)" system --build-dir "$(JAVA_BUILD)" \
		--cc "$(CC)" --cxx "$(JAVA_ZERO_CXX)" --ld "$(WASM_LD)" --jobs "$(JAVA_ZERO_JOBS)" \
		--runner "$(abspath $(WASM_RUNNER))"

test-java-zero-yield: aux-test-runner java-ffi
	$(PYTHON) "$(JAVA_ZERO_BUILD)" yield --build-dir "$(JAVA_BUILD)" \
		--cc "$(CC)" --cxx "$(JAVA_ZERO_CXX)" --ld "$(WASM_LD)" --jobs "$(JAVA_ZERO_JOBS)" \
		--runner "$(abspath $(WASM_RUNNER))"

.PHONY: test-java-zero-file
test-java-zero-file: aux-test-runner java-ffi
	$(PYTHON) "$(JAVA_ZERO_BUILD)" file --build-dir "$(JAVA_BUILD)" \
		--cc "$(CC)" --cxx "$(JAVA_ZERO_CXX)" --ld "$(WASM_LD)" --jobs "$(JAVA_ZERO_JOBS)" \
		--runner "$(abspath $(WASM_RUNNER))"

.PHONY: test-java-zero-lookup
test-java-zero-lookup: aux-test-runner java-ffi
	$(PYTHON) "$(JAVA_ZERO_BUILD)" lookup --build-dir "$(JAVA_BUILD)" \
		--cc "$(CC)" --cxx "$(JAVA_ZERO_CXX)" --ld "$(WASM_LD)" --jobs "$(JAVA_ZERO_JOBS)" \
		--runner "$(abspath $(WASM_RUNNER))"

.PHONY: test-java-zero-tasks
test-java-zero-tasks: aux-test-runner java-ffi
	$(PYTHON) "$(JAVA_ZERO_BUILD)" tasks --build-dir "$(JAVA_BUILD)" \
		--cc "$(CC)" --cxx "$(JAVA_ZERO_CXX)" --ld "$(WASM_LD)" --jobs "$(JAVA_ZERO_JOBS)" \
		--runner "$(abspath $(WASM_RUNNER))"

.PHONY: test-java-zero-memory
test-java-zero-memory: aux-test-runner java-ffi
	$(PYTHON) "$(JAVA_ZERO_BUILD)" memory --build-dir "$(JAVA_BUILD)" \
		--cc "$(CC)" --cxx "$(JAVA_ZERO_CXX)" --ld "$(WASM_LD)" --jobs "$(JAVA_ZERO_JOBS)" \
		--runner "$(abspath $(WASM_RUNNER))"

.PHONY: test-java-zero-errors
test-java-zero-errors: aux-test-runner java-ffi
	$(PYTHON) "$(JAVA_ZERO_BUILD)" errors --build-dir "$(JAVA_BUILD)" \
		--cc "$(CC)" --cxx "$(JAVA_ZERO_CXX)" --ld "$(WASM_LD)" --jobs "$(JAVA_ZERO_JOBS)" \
		--runner "$(abspath $(WASM_RUNNER))"

.PHONY: test-java-zero-spawn
test-java-zero-spawn: aux-test-runner java-ffi
	$(PYTHON) "$(JAVA_ZERO_BUILD)" spawn --build-dir "$(JAVA_BUILD)" \
		--cc "$(CC)" --cxx "$(JAVA_ZERO_CXX)" --ld "$(WASM_LD)" --jobs "$(JAVA_ZERO_JOBS)" \
		--runner "$(abspath $(WASM_RUNNER))"

java-abi-probes:
	$(PYTHON) "$(JAVA_PROBES)" --build-dir "$(JAVA_BUILD)/probes" --cc "$(CC)" --ld "$(WASM_LD)"

test-java-abi: aux-test-runner
	$(PYTHON) "$(JAVA_PROBES)" --build-dir "$(JAVA_BUILD)/probes" --cc "$(CC)" --ld "$(WASM_LD)" --run --runner "$(abspath $(WASM_RUNNER))"

.PHONY: test-java-memory-profile
test-java-memory-profile: aux-test-runner
	$(MAKE) LIBC_PROFILE=legacy install-libc
	$(MAKE) LIBC_PROFILE=shared-v1 install-libc
	$(PYTHON) "$(JAVA_PROBES)" --build-dir "$(JAVA_BUILD)/profile-probes" --cc "$(CC)" --ld "$(WASM_LD)" --memory-profiles --run --runner "$(abspath $(WASM_RUNNER))"

.PHONY: test-java-tls-template
test-java-tls-template: aux-test-runner
	$(MAKE) LIBC_PROFILE=shared-v1 install-libc
	$(PYTHON) "$(JAVA_PROBES)" --build-dir "$(JAVA_BUILD)/tls-probes" --cc "$(CC)" --ld "$(WASM_LD)" --tls-templates --run --runner "$(abspath $(WASM_RUNNER))"

.PHONY: test-java-pthread
test-java-pthread: aux-test-runner
	$(MAKE) LIBC_PROFILE=legacy install-libc
	$(MAKE) LIBC_PROFILE=shared-v1 install-libc
	$(PYTHON) "$(JAVA_PROBES)" --build-dir "$(JAVA_BUILD)/pthread-probes" --cc "$(CC)" --ld "$(WASM_LD)" --pthreads --run --runner "$(abspath $(WASM_RUNNER))"

.PHONY: test-java-mutex
test-java-mutex: aux-test-runner
	$(MAKE) LIBC_PROFILE=legacy install-libc
	$(MAKE) LIBC_PROFILE=shared-v1 install-libc
	$(PYTHON) "$(JAVA_PROBES)" --build-dir "$(JAVA_BUILD)/mutex-probes" --cc "$(CC)" --ld "$(WASM_LD)" --memory-profiles --mutexes --run --runner "$(abspath $(WASM_RUNNER))"

.PHONY: test-java-allocator
test-java-allocator: aux-test-runner
	$(MAKE) LIBC_PROFILE=legacy install-libc
	$(MAKE) LIBC_PROFILE=shared-v1 install-libc
	$(PYTHON) "$(JAVA_PROBES)" --build-dir "$(JAVA_BUILD)/allocator-probes" --cc "$(CC)" --ld "$(WASM_LD)" --memory-profiles --allocator --run --runner "$(abspath $(WASM_RUNNER))"

.PHONY: test-java-loader-fork test-java-loader-fork-browser
.PHONY: java-fork-math-audit
.PHONY: java-fork-inventory-audit
java-fork-inventory-audit: java-fork-math-audit
	$(PYTHON) "$(REPO_ROOT)/src/engine/test/java-runtime/fork-source-inventory.py" \
		--build-dir "$(JAVA_BUILD)/fork-inventory"
	$(PYTHON) "$(REPO_ROOT)/src/engine/test/java-runtime/fork-import-audit.py" \
		--build-dir "$(JAVA_BUILD)/fork-inventory"

java-fork-math-audit:
	$(MAKE) LIBC_PROFILE=shared-v1 libc
	$(PYTHON) "$(REPO_ROOT)/src/engine/test/java-runtime/fork-math-audit.py" \
		--build-dir "$(JAVA_BUILD)/fork-inventory"

test-java-loader-fork: aux-test-runner
	$(MAKE) LIBC_PROFILE=shared-v1 install-libc
	$(PYTHON) "$(REPO_ROOT)/src/engine/test/java-runtime/loader-fork-schedules.py" \
		--build-dir "$(JAVA_BUILD)/loader-fork" --runner "$(abspath $(WASM_RUNNER))" --cc "$(CC)" --ld "$(WASM_LD)"

test-java-loader-fork-browser: test-java-loader-fork
	$(MAKE) -C "$(REPO_ROOT)/src/html-rt" bash-html
	node "$(REPO_ROOT)/src/html-rt/test/guest-session/worker.cjs" \
		"$(REPO_ROOT)/build/html-rt/bash.html" "$(JAVA_BUILD)/loader-fork/browser.json"
	node "$(REPO_ROOT)/src/html-rt/test/offline-browser.cjs" \
		"$(REPO_ROOT)/build/html-rt/bash.html" --guest-session-only="$(JAVA_BUILD)/loader-fork/browser.json"

.PHONY: test-java-stdio-fork test-java-stdio-fork-browser
.PHONY: test-java-counter-fork test-java-counter-fork-browser
.PHONY: test-java-system-v-message test-java-system-v-message-browser
.PHONY: test-java-posix-message test-java-posix-message-browser
.PHONY: test-java-aio test-java-aio-browser
.PHONY: test-java-cancellation-matrix test-java-cancellation-matrix-browser
.PHONY: test-java-cancellation-handoff test-java-cancellation-handoff-browser
.PHONY: test-java-condition-cancel test-java-condition-cancel-browser
test-java-condition-cancel: aux-test-runner
	$(MAKE) LIBC_PROFILE=shared-v1 install-libc
	$(PYTHON) "$(REPO_ROOT)/src/engine/test/java-runtime/system-v-message.py" --condition-cancel \
		--build-dir "$(JAVA_BUILD)/condition-cancel" --runner "$(abspath $(WASM_RUNNER))" --cc "$(CC)" --ld "$(WASM_LD)" --run

test-java-condition-cancel-browser: test-java-condition-cancel
	$(MAKE) -C "$(REPO_ROOT)/src/html-rt" bash-html
	cd "$(REPO_ROOT)" && node "$(REPO_ROOT)/src/html-rt/test/guest-session/worker.cjs" \
		"$(REPO_ROOT)/build/html-rt/bash.html" "$(JAVA_BUILD)/condition-cancel/shared-browser.json"
	cd "$(REPO_ROOT)" && node "$(REPO_ROOT)/src/html-rt/test/offline-browser.cjs" \
		"$(REPO_ROOT)/build/html-rt/bash.html" --guest-session-only="$(JAVA_BUILD)/condition-cancel/shared-browser.json"
	cp "$(REPO_ROOT)/build/html-rt/offline-browser-check/shared-browser-session-results.json" "$(JAVA_BUILD)/condition-cancel/shared-chromium.json"

test-java-cancellation-handoff: aux-test-runner
	$(MAKE) LIBC_PROFILE=shared-v1 install-libc
	$(PYTHON) "$(REPO_ROOT)/src/engine/test/java-runtime/cancellation-handoff.py" \
		--build-dir "$(JAVA_BUILD)/cancellation-handoff" --runner "$(abspath $(WASM_RUNNER))" --cc "$(CC)" --ld "$(WASM_LD)" --run

test-java-cancellation-handoff-browser: test-java-cancellation-handoff
	$(MAKE) -C "$(REPO_ROOT)/src/html-rt" bash-html
	cd "$(REPO_ROOT)" && node "$(REPO_ROOT)/src/html-rt/test/guest-session/worker.cjs" \
		"$(REPO_ROOT)/build/html-rt/bash.html" "$(JAVA_BUILD)/cancellation-handoff/browser.json"
	cd "$(REPO_ROOT)" && node "$(REPO_ROOT)/src/html-rt/test/offline-browser.cjs" \
		"$(REPO_ROOT)/build/html-rt/bash.html" --guest-session-only="$(JAVA_BUILD)/cancellation-handoff/browser.json"
	cp "$(REPO_ROOT)/build/html-rt/offline-browser-check/browser-session-results.json" "$(JAVA_BUILD)/cancellation-handoff/chromium.json"

test-java-cancellation-matrix: aux-test-runner
	$(MAKE) LIBC_PROFILE=legacy install-libc
	$(MAKE) LIBC_PROFILE=shared-v1 install-libc
	$(PYTHON) "$(REPO_ROOT)/src/engine/test/java-runtime/system-v-message.py" --cancellation \
		--build-dir "$(JAVA_BUILD)/cancellation-matrix" --runner "$(abspath $(WASM_RUNNER))" --cc "$(CC)" --ld "$(WASM_LD)" --run
	$(PYTHON) "$(REPO_ROOT)/src/engine/test/java-runtime/system-v-message.py" --cancellation --offset32 \
		--build-dir "$(JAVA_BUILD)/cancellation-matrix-offset32" --runner "$(abspath $(WASM_RUNNER))" --cc "$(CC)" --ld "$(WASM_LD)" --run

test-java-cancellation-matrix-browser: test-java-cancellation-matrix
	$(MAKE) -C "$(REPO_ROOT)/src/html-rt" bash-html
	cd "$(REPO_ROOT)" && for variant in cancellation-matrix cancellation-matrix-offset32; do \
		node src/html-rt/test/guest-session/worker.cjs build/html-rt/bash.html "$(JAVA_BUILD)/$$variant/shared-browser.json" || exit $$?; \
		node src/html-rt/test/offline-browser.cjs build/html-rt/bash.html --guest-session-only="$(JAVA_BUILD)/$$variant/shared-browser.json" || exit $$?; \
		cp build/html-rt/offline-browser-check/shared-browser-session-results.json "$(JAVA_BUILD)/$$variant/shared-chromium.json" || exit $$?; \
	done

test-java-aio: aux-test-runner
	$(MAKE) LIBC_PROFILE=legacy install-libc
	$(MAKE) LIBC_PROFILE=shared-v1 install-libc
	$(PYTHON) "$(REPO_ROOT)/src/engine/test/java-runtime/system-v-message.py" --aio \
		--build-dir "$(JAVA_BUILD)/aio" --runner "$(abspath $(WASM_RUNNER))" --cc "$(CC)" --ld "$(WASM_LD)" --run
	$(PYTHON) "$(REPO_ROOT)/src/engine/test/java-runtime/system-v-message.py" --aio --offset32 \
		--build-dir "$(JAVA_BUILD)/aio-offset32" --runner "$(abspath $(WASM_RUNNER))" --cc "$(CC)" --ld "$(WASM_LD)" --run

test-java-aio-browser: test-java-aio
	$(MAKE) -C "$(REPO_ROOT)/src/html-rt" bash-html
	cd "$(REPO_ROOT)" && for variant in aio aio-offset32; do \
		for profile in legacy shared; do \
			node src/html-rt/test/guest-session/worker.cjs build/html-rt/bash.html "$(JAVA_BUILD)/$$variant/$$profile-browser.json" || exit $$?; \
			node src/html-rt/test/offline-browser.cjs build/html-rt/bash.html --guest-session-only="$(JAVA_BUILD)/$$variant/$$profile-browser.json" || exit $$?; \
			cp "build/html-rt/offline-browser-check/$$profile-browser-session-results.json" "$(JAVA_BUILD)/$$variant/$$profile-chromium.json" || exit $$?; \
		done; \
	done

test-java-posix-message: aux-test-runner
	$(MAKE) LIBC_PROFILE=legacy install-libc
	$(MAKE) LIBC_PROFILE=shared-v1 install-libc
	$(PYTHON) "$(REPO_ROOT)/src/engine/test/java-runtime/system-v-message.py" --posix \
		--build-dir "$(JAVA_BUILD)/posix-message" --runner "$(abspath $(WASM_RUNNER))" --cc "$(CC)" --ld "$(WASM_LD)" --run

test-java-posix-message-browser: test-java-posix-message
	$(MAKE) -C "$(REPO_ROOT)/src/html-rt" bash-html
	cd "$(REPO_ROOT)" && node "$(REPO_ROOT)/src/html-rt/test/guest-session/worker.cjs" \
		"$(REPO_ROOT)/build/html-rt/bash.html" "$(JAVA_BUILD)/posix-message/legacy-browser.json"
	cd "$(REPO_ROOT)" && node "$(REPO_ROOT)/src/html-rt/test/guest-session/worker.cjs" \
		"$(REPO_ROOT)/build/html-rt/bash.html" "$(JAVA_BUILD)/posix-message/shared-browser.json"
	node "$(REPO_ROOT)/src/html-rt/test/offline-browser.cjs" \
		"$(REPO_ROOT)/build/html-rt/bash.html" --guest-session-only="$(JAVA_BUILD)/posix-message/legacy-browser.json"
	cp "$(REPO_ROOT)/build/html-rt/offline-browser-check/legacy-browser-session-results.json" "$(JAVA_BUILD)/posix-message/legacy-chromium.json"
	node "$(REPO_ROOT)/src/html-rt/test/offline-browser.cjs" \
		"$(REPO_ROOT)/build/html-rt/bash.html" --guest-session-only="$(JAVA_BUILD)/posix-message/shared-browser.json"
	cp "$(REPO_ROOT)/build/html-rt/offline-browser-check/shared-browser-session-results.json" "$(JAVA_BUILD)/posix-message/shared-chromium.json"

test-java-system-v-message: aux-test-runner
	$(MAKE) LIBC_PROFILE=legacy install-libc
	$(MAKE) LIBC_PROFILE=shared-v1 install-libc
	$(PYTHON) "$(REPO_ROOT)/src/engine/test/java-runtime/system-v-message.py" \
		--build-dir "$(JAVA_BUILD)/system-v-message" --runner "$(abspath $(WASM_RUNNER))" --cc "$(CC)" --ld "$(WASM_LD)" --run

test-java-system-v-message-browser: test-java-system-v-message
	$(MAKE) -C "$(REPO_ROOT)/src/html-rt" bash-html
	cd "$(REPO_ROOT)" && node "$(REPO_ROOT)/src/html-rt/test/guest-session/worker.cjs" \
		"$(REPO_ROOT)/build/html-rt/bash.html" "$(JAVA_BUILD)/system-v-message/legacy-browser.json"
	cd "$(REPO_ROOT)" && node "$(REPO_ROOT)/src/html-rt/test/guest-session/worker.cjs" \
		"$(REPO_ROOT)/build/html-rt/bash.html" "$(JAVA_BUILD)/system-v-message/shared-browser.json"
	node "$(REPO_ROOT)/src/html-rt/test/offline-browser.cjs" \
		"$(REPO_ROOT)/build/html-rt/bash.html" --guest-session-only="$(JAVA_BUILD)/system-v-message/legacy-browser.json"
	cp "$(REPO_ROOT)/build/html-rt/offline-browser-check/legacy-browser-session-results.json" "$(JAVA_BUILD)/system-v-message/legacy-chromium.json"
	node "$(REPO_ROOT)/src/html-rt/test/offline-browser.cjs" \
		"$(REPO_ROOT)/build/html-rt/bash.html" --guest-session-only="$(JAVA_BUILD)/system-v-message/shared-browser.json"
	cp "$(REPO_ROOT)/build/html-rt/offline-browser-check/shared-browser-session-results.json" "$(JAVA_BUILD)/system-v-message/shared-chromium.json"

.PHONY: test-java-condition-fork test-java-condition-fork-browser
test-java-condition-fork: aux-test-runner
	$(MAKE) LIBC_PROFILE=shared-v1 libc
	$(PYTHON) "$(REPO_ROOT)/src/engine/test/java-runtime/condition-fork-schedules.py" \
		--build-dir "$(JAVA_BUILD)/condition-fork" --runner "$(abspath $(WASM_RUNNER))" --cc "$(CC)" --ld "$(WASM_LD)"

test-java-condition-fork-browser: test-java-condition-fork
	$(MAKE) -C "$(REPO_ROOT)/src/html-rt" bash-html
	node "$(REPO_ROOT)/src/html-rt/test/guest-session/worker.cjs" \
		"$(REPO_ROOT)/build/html-rt/bash.html" "$(JAVA_BUILD)/condition-fork/browser.json"
	node "$(REPO_ROOT)/src/html-rt/test/offline-browser.cjs" \
		"$(REPO_ROOT)/build/html-rt/bash.html" --guest-session-only="$(JAVA_BUILD)/condition-fork/browser.json"

test-java-counter-fork: aux-test-runner
	$(MAKE) LIBC_PROFILE=shared-v1 libc
	$(PYTHON) "$(REPO_ROOT)/src/engine/test/java-runtime/counter-fork-schedules.py" \
		--build-dir "$(JAVA_BUILD)/counter-fork" --runner "$(abspath $(WASM_RUNNER))" --cc "$(CC)" --ld "$(WASM_LD)"

test-java-counter-fork-browser: test-java-counter-fork
	$(MAKE) -C "$(REPO_ROOT)/src/html-rt" bash-html
	node "$(REPO_ROOT)/src/html-rt/test/guest-session/worker.cjs" \
		"$(REPO_ROOT)/build/html-rt/bash.html" "$(JAVA_BUILD)/counter-fork/browser.json"
	node "$(REPO_ROOT)/src/html-rt/test/offline-browser.cjs" \
		"$(REPO_ROOT)/build/html-rt/bash.html" --guest-session-only="$(JAVA_BUILD)/counter-fork/browser.json"

.PHONY: test-java-stdio-io-fork test-java-stdio-io-fork-browser
.PHONY: test-java-publication-fork test-java-publication-fork-browser
.PHONY: test-java-stdio-publication-fork test-java-stdio-publication-fork-browser
test-java-stdio-publication-fork: aux-test-runner
	$(MAKE) LIBC_PROFILE=shared-v1 libc
	$(PYTHON) "$(REPO_ROOT)/src/engine/test/java-runtime/publication-fork-schedules.py" --stdio \
		--build-dir "$(JAVA_BUILD)/stdio-publication-fork" --runner "$(abspath $(WASM_RUNNER))" --cc "$(CC)" --ld "$(WASM_LD)"

test-java-stdio-publication-fork-browser: test-java-stdio-publication-fork
	$(MAKE) -C "$(REPO_ROOT)/src/html-rt" bash-html
	node "$(REPO_ROOT)/src/html-rt/test/guest-session/worker.cjs" \
		"$(REPO_ROOT)/build/html-rt/bash.html" "$(JAVA_BUILD)/stdio-publication-fork/browser.json"
	node "$(REPO_ROOT)/src/html-rt/test/offline-browser.cjs" \
		"$(REPO_ROOT)/build/html-rt/bash.html" --guest-session-only="$(JAVA_BUILD)/stdio-publication-fork/browser.json"

test-java-publication-fork: aux-test-runner
	$(MAKE) LIBC_PROFILE=shared-v1 libc
	$(PYTHON) "$(REPO_ROOT)/src/engine/test/java-runtime/publication-fork-schedules.py" \
		--build-dir "$(JAVA_BUILD)/publication-fork" --runner "$(abspath $(WASM_RUNNER))" --cc "$(CC)" --ld "$(WASM_LD)"

test-java-publication-fork-browser: test-java-publication-fork
	$(MAKE) -C "$(REPO_ROOT)/src/html-rt" bash-html
	node "$(REPO_ROOT)/src/html-rt/test/guest-session/worker.cjs" \
		"$(REPO_ROOT)/build/html-rt/bash.html" "$(JAVA_BUILD)/publication-fork/browser.json"
	node "$(REPO_ROOT)/src/html-rt/test/offline-browser.cjs" \
		"$(REPO_ROOT)/build/html-rt/bash.html" --guest-session-only="$(JAVA_BUILD)/publication-fork/browser.json"

test-java-stdio-fork: aux-test-runner
	$(MAKE) LIBC_PROFILE=shared-v1 libc
	$(PYTHON) "$(REPO_ROOT)/src/engine/test/java-runtime/stdio-fork-schedules.py" \
		--build-dir "$(JAVA_BUILD)/stdio-fork" --runner "$(abspath $(WASM_RUNNER))" --cc "$(CC)" --ld "$(WASM_LD)"

test-java-stdio-fork-browser: test-java-stdio-fork
	$(MAKE) -C "$(REPO_ROOT)/src/html-rt" bash-html
	node "$(REPO_ROOT)/src/html-rt/test/guest-session/worker.cjs" \
		"$(REPO_ROOT)/build/html-rt/bash.html" "$(JAVA_BUILD)/stdio-fork/browser.json"
	node "$(REPO_ROOT)/src/html-rt/test/offline-browser.cjs" \
		"$(REPO_ROOT)/build/html-rt/bash.html" --guest-session-only="$(JAVA_BUILD)/stdio-fork/browser.json"

test-java-stdio-io-fork: aux-test-runner
	$(MAKE) LIBC_PROFILE=shared-v1 libc
	$(PYTHON) "$(REPO_ROOT)/src/engine/test/java-runtime/stdio-io-fork-schedules.py" \
		--build-dir "$(JAVA_BUILD)/stdio-io-fork" --runner "$(abspath $(WASM_RUNNER))" --cc "$(CC)" --ld "$(WASM_LD)"

test-java-stdio-io-fork-browser: test-java-stdio-io-fork
	$(MAKE) -C "$(REPO_ROOT)/src/html-rt" bash-html
	node "$(REPO_ROOT)/src/html-rt/test/guest-session/worker.cjs" \
		"$(REPO_ROOT)/build/html-rt/bash.html" "$(JAVA_BUILD)/stdio-io-fork/browser.json"
	node "$(REPO_ROOT)/src/html-rt/test/offline-browser.cjs" \
		"$(REPO_ROOT)/build/html-rt/bash.html" --guest-session-only="$(JAVA_BUILD)/stdio-io-fork/browser.json"

.PHONY: test-java-stdio
test-java-stdio: aux-test-runner
	$(MAKE) LIBC_PROFILE=legacy install-libc
	$(MAKE) LIBC_PROFILE=shared-v1 install-libc
	$(PYTHON) "$(JAVA_PROBES)" --build-dir "$(JAVA_BUILD)/stdio-probes" --cc "$(CC)" --ld "$(WASM_LD)" --memory-profiles --stdio --run --runner "$(abspath $(WASM_RUNNER))"

.PHONY: test-java-exit test-java-exit-browser
test-java-exit: aux-test-runner
	$(MAKE) LIBC_PROFILE=legacy install-libc
	$(MAKE) LIBC_PROFILE=shared-v1 install-libc
	$(PYTHON) "$(JAVA_PROBES)" --build-dir "$(JAVA_BUILD)/exit-probes" --cc "$(CC)" --ld "$(WASM_LD)" --memory-profiles --exit-registrations --run --runner "$(abspath $(WASM_RUNNER))"

test-java-exit-browser: test-java-exit
	$(MAKE) -C "$(REPO_ROOT)/src/html-rt" embedding-package
	cd "$(REPO_ROOT)" && node src/html-rt/test/embedding.mjs --java-exit="$(JAVA_BUILD)/exit-probes"
	node "$(REPO_ROOT)/src/html-rt/test/embedding-browser.cjs" \
		"$(REPO_ROOT)/build/html-rt/embedding/embedding.html" --java-exit="$(JAVA_BUILD)/exit-probes"

.PHONY: test-java-exit-fork-schedules test-java-exit-fork-schedules-browser
.PHONY: test-java-callback-fork-schedules test-java-callback-fork-schedules-browser
test-java-callback-fork-schedules: test-java-exit-fork-schedules
test-java-callback-fork-schedules-browser: test-java-exit-fork-schedules-browser

test-java-exit-fork-schedules: aux-test-runner test-java-once
	$(MAKE) LIBC_PROFILE=shared-v1 libc
	$(PYTHON) "$(REPO_ROOT)/src/engine/test/java-runtime/exit-fork-schedules.py" \
		--build-dir "$(JAVA_BUILD)/exit-fork-schedules" --cc "$(CC)" --ld "$(WASM_LD)" \
		--once-probes "$(JAVA_BUILD)/once-probes" \
		--runner "$(abspath $(WASM_RUNNER))" --run

test-java-exit-fork-schedules-browser: test-java-exit-fork-schedules
	$(MAKE) -C "$(REPO_ROOT)/src/html-rt" embedding-package
	cd "$(REPO_ROOT)" && node src/html-rt/test/embedding.mjs --java-exit-fork-schedules="$(JAVA_BUILD)/exit-fork-schedules"
	node "$(REPO_ROOT)/src/html-rt/test/embedding-browser.cjs" \
		"$(REPO_ROOT)/build/html-rt/embedding/embedding.html" --java-exit-fork-schedules="$(JAVA_BUILD)/exit-fork-schedules"

.PHONY: test-java-environment test-java-environment-browser
test-java-environment: aux-test-runner
	$(MAKE) LIBC_PROFILE=legacy install-libc
	$(MAKE) LIBC_PROFILE=shared-v1 install-libc
	$(PYTHON) "$(JAVA_PROBES)" --build-dir "$(JAVA_BUILD)/environment-probes" --cc "$(CC)" --ld "$(WASM_LD)" --memory-profiles --environment --run --runner "$(abspath $(WASM_RUNNER))"

test-java-environment-browser: test-java-environment
	$(MAKE) -C "$(REPO_ROOT)/src/html-rt" embedding
	node "$(REPO_ROOT)/src/html-rt/test/embedding-browser.cjs" \
		"$(REPO_ROOT)/build/html-rt/embedding/embedding.html" \
		--java-environment="$(JAVA_BUILD)/environment-probes"

.PHONY: test-java-libc-state
test-java-libc-state: aux-test-runner
	$(MAKE) LIBC_PROFILE=legacy install-libc
	$(MAKE) LIBC_PROFILE=shared-v1 install-libc
	$(PYTHON) "$(JAVA_PROBES)" --build-dir "$(JAVA_BUILD)/libc-state-probes" --cc "$(CC)" --ld "$(WASM_LD)" --memory-profiles --libc-state --run --runner "$(abspath $(WASM_RUNNER))"
	$(MAKE) -C "$(REPO_ROOT)/src/cli-rt" java-entropy-probe JAVA_GUEST="$(JAVA_BUILD)/libc-state-probes/pthread-libc-state.wasm"

.PHONY: test-java-credentials
test-java-credentials: aux-test-runner
	$(MAKE) LIBC_PROFILE=legacy install-libc
	$(MAKE) LIBC_PROFILE=shared-v1 install-libc
	$(PYTHON) "$(JAVA_PROBES)" --build-dir "$(JAVA_BUILD)/credential-probes" --cc "$(CC)" --ld "$(WASM_LD)" --memory-profiles --credentials --run --runner "$(abspath $(WASM_RUNNER))"

.PHONY: test-java-accounts
test-java-accounts: aux-test-runner
	$(MAKE) LIBC_PROFILE=legacy install-libc
	$(MAKE) LIBC_PROFILE=shared-v1 install-libc
	$(PYTHON) "$(JAVA_PROBES)" --build-dir "$(JAVA_BUILD)/account-probes" --cc "$(CC)" --ld "$(WASM_LD)" --memory-profiles --accounts --run --runner "$(abspath $(WASM_RUNNER))"

.PHONY: test-java-resource-limits
test-java-resource-limits: aux-test-runner
	$(MAKE) LIBC_PROFILE=legacy install-libc
	$(MAKE) LIBC_PROFILE=shared-v1 install-libc
	$(PYTHON) "$(JAVA_PROBES)" --build-dir "$(JAVA_BUILD)/rlimit-probes" --cc "$(CC)" --ld "$(WASM_LD)" --memory-profiles --resource-limits --run --runner "$(abspath $(WASM_RUNNER))"

.PHONY: test-java-conditions
test-java-conditions: aux-test-runner
	$(MAKE) LIBC_PROFILE=legacy install-libc
	$(MAKE) LIBC_PROFILE=shared-v1 install-libc
	$(PYTHON) "$(JAVA_PROBES)" --build-dir "$(JAVA_BUILD)/condition-probes" --cc "$(CC)" --ld "$(WASM_LD)" --memory-profiles --conditions --run --runner "$(abspath $(WASM_RUNNER))"
	$(PYTHON) "$(REPO_ROOT)/src/engine/test/java-runtime/condition-schedules.py" --build-dir "$(JAVA_BUILD)/condition-schedules" --cc "$(CC)" --ld "$(WASM_LD)" --run --runner "$(abspath $(WASM_RUNNER))"

.PHONY: test-java-semaphores
test-java-semaphores: aux-test-runner
	$(MAKE) LIBC_PROFILE=legacy install-libc
	$(MAKE) LIBC_PROFILE=shared-v1 install-libc
	$(PYTHON) "$(JAVA_PROBES)" --build-dir "$(JAVA_BUILD)/semaphore-probes" --cc "$(CC)" --ld "$(WASM_LD)" --memory-profiles --semaphores --run --runner "$(abspath $(WASM_RUNNER))"
	$(PYTHON) "$(REPO_ROOT)/src/engine/test/java-runtime/semaphore-schedules.py" --build-dir "$(JAVA_BUILD)/semaphore-schedules" --cc "$(CC)" --ld "$(WASM_LD)" --run --runner "$(abspath $(WASM_RUNNER))"

.PHONY: test-java-callback-pins
test-java-callback-pins: aux-test-runner
	$(MAKE) LIBC_PROFILE=legacy install-libc
	$(MAKE) LIBC_PROFILE=shared-v1 install-libc
	$(PYTHON) "$(JAVA_PROBES)" --build-dir "$(JAVA_BUILD)/callback-pin-probes" --cc "$(CC)" --ld "$(WASM_LD)" --memory-profiles --callback-pins --run --runner "$(abspath $(WASM_RUNNER))"

.PHONY: test-java-thread-finalization
test-java-thread-finalization: aux-test-runner
	$(MAKE) LIBC_PROFILE=legacy install-libc
	$(MAKE) LIBC_PROFILE=shared-v1 install-libc
	$(PYTHON) "$(JAVA_PROBES)" --build-dir "$(JAVA_BUILD)/finalization-probes" --cc "$(CC)" --ld "$(WASM_LD)" --memory-profiles --thread-finalization --run --runner "$(abspath $(WASM_RUNNER))"

.PHONY: test-java-keys
test-java-keys: aux-test-runner
	$(MAKE) LIBC_PROFILE=legacy install-libc
	$(MAKE) LIBC_PROFILE=shared-v1 install-libc
	$(PYTHON) "$(JAVA_PROBES)" --build-dir "$(JAVA_BUILD)/key-probes" --cc "$(CC)" --ld "$(WASM_LD)" --memory-profiles --keys --run --runner "$(abspath $(WASM_RUNNER))"

.PHONY: test-java-constructor-keys
test-java-constructor-keys: aux-test-runner
	$(MAKE) LIBC_PROFILE=legacy install-libc
	$(MAKE) LIBC_PROFILE=shared-v1 install-libc
	$(PYTHON) "$(JAVA_PROBES)" --build-dir "$(JAVA_BUILD)/constructor-key-probes" --cc "$(CC)" --ld "$(WASM_LD)" --memory-profiles --constructor-keys --run --runner "$(abspath $(WASM_RUNNER))"

.PHONY: test-java-tls-dtors
test-java-tls-dtors: aux-test-runner
	$(MAKE) LIBC_PROFILE=legacy install-libc
	$(MAKE) LIBC_PROFILE=shared-v1 install-libc
	$(PYTHON) "$(JAVA_PROBES)" --build-dir "$(JAVA_BUILD)/tls-dtor-probes" --cc "$(CC)" --ld "$(WASM_LD)" --memory-profiles --tls-dtors --run --runner "$(abspath $(WASM_RUNNER))"

.PHONY: test-java-cleanup test-java-cleanup-browser
test-java-cleanup: aux-test-runner
	$(MAKE) LIBC_PROFILE=legacy install-libc
	$(MAKE) LIBC_PROFILE=shared-v1 install-libc
	$(PYTHON) "$(JAVA_PROBES)" --build-dir "$(JAVA_BUILD)/cleanup-probes" --cc "$(CC)" --ld "$(WASM_LD)" --memory-profiles --cleanups --run --runner "$(abspath $(WASM_RUNNER))"

test-java-cleanup-browser: test-java-cleanup
	$(MAKE) -C "$(REPO_ROOT)/src/html-rt" embedding-package
	node "$(REPO_ROOT)/src/html-rt/test/embedding-browser.cjs" \
		"$(REPO_ROOT)/build/html-rt/embedding/embedding.html" \
		--java-cleanup="$(JAVA_BUILD)/cleanup-probes"

.PHONY: test-java-once test-java-once-browser
test-java-once: aux-test-runner
	$(MAKE) LIBC_PROFILE=legacy install-libc
	$(MAKE) LIBC_PROFILE=shared-v1 install-libc
	$(PYTHON) "$(JAVA_PROBES)" --build-dir "$(JAVA_BUILD)/once-probes" --cc "$(CC)" --ld "$(WASM_LD)" --memory-profiles --once --run --runner "$(abspath $(WASM_RUNNER))"

test-java-once-browser: test-java-once
	$(MAKE) -C "$(REPO_ROOT)/src/html-rt" embedding
	node "$(REPO_ROOT)/src/html-rt/test/embedding-browser.cjs" \
		"$(REPO_ROOT)/build/html-rt/embedding/embedding.html" \
		--java-once="$(JAVA_BUILD)/once-probes"

.PHONY: test-java-rwlock
test-java-rwlock: aux-test-runner
	$(MAKE) LIBC_PROFILE=legacy install-libc
	$(MAKE) LIBC_PROFILE=shared-v1 install-libc
	$(PYTHON) "$(JAVA_PROBES)" --build-dir "$(JAVA_BUILD)/rwlock-probes" --cc "$(CC)" --ld "$(WASM_LD)" --memory-profiles --rwlocks --run --runner "$(abspath $(WASM_RUNNER))"
	$(PYTHON) "$(REPO_ROOT)/src/engine/test/java-runtime/rwlock-schedules.py" --build-dir "$(JAVA_BUILD)/rwlock-schedules" --cc "$(CC)" --ld "$(WASM_LD)" --run --runner "$(abspath $(WASM_RUNNER))"

.PHONY: test-java-rwlock-browser
test-java-rwlock-browser: test-java-rwlock
	$(MAKE) -C "$(REPO_ROOT)/src/html-rt" BUILD_DIR="$(REPO_ROOT)/build/html-rt" \
		EMBEDDING_DIR="$(REPO_ROOT)/build/html-rt/embedding" embedding-package
	node "$(REPO_ROOT)/src/html-rt/test/embedding-browser.cjs" \
		"$(REPO_ROOT)/build/html-rt/embedding/embedding.html" \
		--java-rwlocks="$(JAVA_BUILD)/rwlock-probes"

# Private pinned libffi dependency for the threaded Zero target; publication
# remains part of the eventual Java executable/runtime-image installation.
JAVA_FFI_DIR := $(JAVA_DIR)/ffi
JAVA_FFI_BUILD := $(JAVA_BUILD)/ffi
JAVA_FFI_AR ?= llvm-ar
JAVA_FFI_FLAGS := $(WASM_CFLAGS) -O2 -Wall -Wextra -Werror -matomics -mbulk-memory \
	-DWASTE_SHARED_MEMORY_V1 -ftls-model=local-exec -I"$(JAVA_FFI_BUILD)/include" \
	-I"$(JAVA_FFI_BUILD)"
JAVA_FFI_NATIVE_DISPATCH := $(JAVA_FFI_BUILD)/native-dispatch.inc
ifneq ($(wildcard $(JAVA_FFI_NATIVE_DISPATCH)),)
JAVA_FFI_FLAGS += -DWASTE_JAVA_NATIVE_DISPATCH
endif
JAVA_FFI_STAMP := $(JAVA_FFI_BUILD)/.prepared
.PHONY: java-ffi
java-ffi: $(JAVA_FFI_BUILD)/libffi.a

$(JAVA_FFI_STAMP): $(JAVA_FFI_DIR)/prepare.py $(JAVA_FFI_DIR)/ffitarget.h $(JAVA_FFI_DIR)/fficonfig.h \
	$(JAVA_DIR)/prepare.py $(JAVA_DIR)/sources.json \
	$(REPO_ROOT)/submodules/libffi/include/ffi.h.in $(REPO_ROOT)/submodules/libffi/include/ffi_common.h \
	$(REPO_ROOT)/submodules/libffi/src/types.c
	mkdir -p "$(@D)"
	$(PYTHON) "$(JAVA_FFI_DIR)/prepare.py" --build-dir "$(JAVA_FFI_BUILD)"
	touch "$@"

$(JAVA_FFI_BUILD)/types.o: $(JAVA_FFI_STAMP) $(JAVA_DIR)/java.mk $(SDK_HEADERS)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(JAVA_FFI_FLAGS) -c "$(JAVA_FFI_BUILD)/types.c" -o "$@"

$(JAVA_FFI_BUILD)/backend.o: $(JAVA_FFI_DIR)/backend.c $(JAVA_FFI_STAMP) $(JAVA_DIR)/java.mk $(SDK_HEADERS) $(wildcard $(JAVA_FFI_NATIVE_DISPATCH))
	$(CC) $(CPPFLAGS) $(CFLAGS) $(JAVA_FFI_FLAGS) -c "$<" -o "$@"

$(JAVA_FFI_BUILD)/libffi.a: $(JAVA_FFI_BUILD)/types.o $(JAVA_FFI_BUILD)/backend.o
	$(JAVA_FFI_AR) rcs "$@" $^

.PHONY: test-java-scalar
test-java-scalar: aux-test-runner java-ffi
	$(MAKE) LIBC_PROFILE=legacy install-libc
	$(MAKE) LIBC_PROFILE=shared-v1 install-libc
	$(PYTHON) "$(JAVA_PROBES)" --build-dir "$(JAVA_BUILD)/scalar-probes" --ffi-dir "$(JAVA_FFI_BUILD)" --cc "$(CC)" --ld "$(WASM_LD)" --memory-profiles --scalar-calls --run --runner "$(abspath $(WASM_RUNNER))"

.PHONY: test-java-signals
test-java-signals: aux-test-runner
	$(MAKE) LIBC_PROFILE=legacy install-libc
	$(MAKE) LIBC_PROFILE=shared-v1 install-libc
	$(PYTHON) "$(JAVA_PROBES)" --build-dir "$(JAVA_BUILD)/signal-probes" --cc "$(CC)" --ld "$(WASM_LD)" --memory-profiles --signals --pthreads --run --runner "$(abspath $(WASM_RUNNER))"

.PHONY: test-java-zero-threads
test-java-zero-threads: aux-test-runner java-ffi
	$(PYTHON) "$(JAVA_ZERO_BUILD)" threads --build-dir "$(JAVA_BUILD)" \
		--cc "$(CC)" --cxx "$(JAVA_ZERO_CXX)" --ld "$(WASM_LD)" --jobs "$(JAVA_ZERO_JOBS)" \
		--runner "$(abspath $(WASM_RUNNER))"

.PHONY: test-java-zero-primitives
test-java-zero-primitives: aux-test-runner java-ffi
	$(PYTHON) "$(JAVA_ZERO_BUILD)" primitives --build-dir "$(JAVA_BUILD)" \
		--cc "$(CC)" --cxx "$(JAVA_ZERO_CXX)" --ld "$(WASM_LD)" --jobs "$(JAVA_ZERO_JOBS)" \
		--runner "$(abspath $(WASM_RUNNER))"

.PHONY: test-java-zero-frame
test-java-zero-frame: java-zero-hotspot aux-test-runner
	$(MAKE) -f "$(JAVA_DIR)/zero/probe.mk" SPEC="$(JAVA_BUILD)/zero/config/spec.gmk" JVM_VARIANT=zero \
		WASTE_PUBLIC_SOURCE="$(REPO_ROOT)/src/engine/test/java-runtime/zero-frame.cpp" \
		WASTE_PUBLIC_EXTRA_SOURCE="$(JAVA_BUILD)/zero/config/hotspot/variant-zero/libjvm/objs/frame_waste_zero.o" \
		WASTE_PUBLIC_SECOND_SOURCE="$(JAVA_BUILD)/zero/config/hotspot/variant-zero/libjvm/objs/threads_waste.o" \
		WASTE_PUBLIC_OUTPUT="$(JAVA_BUILD)/zero/frame.wasm" public-probe
	printf '%s\n' '/tmp/java-zero-frame.wasm > /tmp/java-zero-frame.bin' \
		'printf "%s\\n" "$$?" > /tmp/java-zero-frame-status.txt' \
		'/bin/wast --verbose /tmp/java-zero-frame.wast' 'exit "$$?"' | \
		"$(abspath $(WASM_RUNNER))" --vfs-root "$(VFS_ROOT)" --timeout-ms 60000 \
		--stage-file /tmp/java-zero-frame.wasm 755 "$(JAVA_BUILD)/zero/frame.wasm" \
		--stage-file /tmp/java-zero-frame.wast 644 "$(REPO_ROOT)/src/vfs/root/test/system/java-runtime/zero-frame.wast" \
		"$(VFS_ROOT)/usr/bin/bash" --norc

.PHONY: test-java-zero-cxx-guard
test-java-zero-cxx-guard: java-zero-hotspot aux-test-runner
	$(MAKE) -f "$(JAVA_DIR)/zero/probe.mk" SPEC="$(JAVA_BUILD)/zero/config/spec.gmk" JVM_VARIANT=zero \
		WASTE_PUBLIC_SOURCE="$(REPO_ROOT)/src/engine/test/java-runtime/zero-cxx-guard.cpp" \
		WASTE_PUBLIC_EXTRA_SOURCE="$(JAVA_BUILD)/zero/config/hotspot/variant-zero/libjvm/objs/cxxguard_waste.o" \
		WASTE_PUBLIC_OUTPUT="$(JAVA_BUILD)/zero/cxx-guard.wasm" public-probe
	printf '%s\n' '/tmp/java-zero-cxx-guard.wasm > /tmp/java-zero-cxx-guard.bin' \
		'printf "%s\\n" "$$?" > /tmp/java-zero-cxx-guard-status' \
		'/tmp/java-zero-cxx-guard.wasm recursive > /tmp/cxx-recursive-output' \
		'printf "%s\\n" "$$?" > /tmp/cxx-recursive-status' \
		'/bin/wast --verbose /tmp/java-zero-cxx-guard.wast' 'exit "$$?"' | \
		"$(abspath $(WASM_RUNNER))" --vfs-root "$(VFS_ROOT)" --timeout-ms 60000 \
		--stage-file /tmp/java-zero-cxx-guard.wasm 755 "$(JAVA_BUILD)/zero/cxx-guard.wasm" \
		--stage-file /tmp/java-zero-cxx-guard.wast 644 "$(REPO_ROOT)/src/vfs/root/test/system/java-runtime/zero-cxx-guard.wast" \
		"$(VFS_ROOT)/usr/bin/bash" --norc

.PHONY: test-java-zero-environ
test-java-zero-environ: java-zero-hotspot aux-test-runner
	$(MAKE) -f "$(JAVA_DIR)/zero/probe.mk" SPEC="$(JAVA_BUILD)/zero/config/spec.gmk" JVM_VARIANT=zero \
		WASTE_PUBLIC_SOURCE="$(REPO_ROOT)/src/engine/test/java-runtime/zero-environ.cpp" \
		WASTE_PUBLIC_EXTRA_SOURCE="$(JAVA_BUILD)/zero/config/hotspot/variant-zero/libjvm/objs/environment_waste.o" \
		WASTE_PUBLIC_OUTPUT="$(JAVA_BUILD)/zero/environ.wasm" public-probe
	printf '%s\n' '/tmp/java-zero-environ.wasm > /tmp/java-zero-environ.bin' \
		'printf "%s\\n" "$$?" > /tmp/java-zero-environ-status' \
		'/bin/wast --verbose /tmp/java-zero-environ.wast' 'exit "$$?"' | \
		"$(abspath $(WASM_RUNNER))" --vfs-root "$(VFS_ROOT)" --timeout-ms 60000 \
		--stage-file /tmp/java-zero-environ.wasm 755 "$(JAVA_BUILD)/zero/environ.wasm" \
		--stage-file /tmp/java-zero-environ.wast 644 "$(REPO_ROOT)/src/vfs/root/test/system/java-runtime/zero-environ.wast" \
		"$(VFS_ROOT)/usr/bin/bash" --norc

.PHONY: test-java-zero-temp
test-java-zero-temp: java-zero-hotspot aux-test-runner
	$(MAKE) -f "$(JAVA_DIR)/zero/probe.mk" SPEC="$(JAVA_BUILD)/zero/config/spec.gmk" JVM_VARIANT=zero \
		WASTE_PUBLIC_SOURCE="$(REPO_ROOT)/src/engine/test/java-runtime/zero-temp.cpp" \
		WASTE_PUBLIC_EXTRA_SOURCE="$(JAVA_BUILD)/zero/config/hotspot/variant-zero/libjvm/objs/system_waste.o" \
		WASTE_PUBLIC_OUTPUT="$(JAVA_BUILD)/zero/temp.wasm" public-probe
	printf '%s\n' '/tmp/java-zero-temp.wasm > /tmp/java-zero-temp.bin' \
		'printf "%s\\n" "$$?" > /tmp/java-zero-temp-status' \
		'/bin/wast --verbose /tmp/java-zero-temp.wast' 'exit "$$?"' | \
		"$(abspath $(WASM_RUNNER))" --vfs-root "$(VFS_ROOT)" --timeout-ms 60000 \
		--stage-file /tmp/java-zero-temp.wasm 755 "$(JAVA_BUILD)/zero/temp.wasm" \
		--stage-file /tmp/java-zero-temp.wast 644 "$(REPO_ROOT)/src/vfs/root/test/system/java-runtime/zero-temp.wast" \
		"$(VFS_ROOT)/usr/bin/bash" --norc

.PHONY: test-java-zero-cpu
test-java-zero-cpu: java-zero-hotspot aux-test-runner
	$(MAKE) -f "$(JAVA_DIR)/zero/probe.mk" SPEC="$(JAVA_BUILD)/zero/config/spec.gmk" JVM_VARIANT=zero \
		WASTE_PUBLIC_SOURCE="$(REPO_ROOT)/src/engine/test/java-runtime/zero-cpu.cpp" \
		WASTE_PUBLIC_EXTRA_SOURCE="$(JAVA_BUILD)/zero/config/hotspot/variant-zero/libjvm/objs/system_waste.o" \
		WASTE_PUBLIC_OUTPUT="$(JAVA_BUILD)/zero/cpu.wasm" public-probe
	printf '%s\n' '/tmp/java-zero-cpu.wasm > /tmp/java-zero-cpu.bin' \
		'printf "%s\\n" "$$?" > /tmp/java-zero-cpu-status' \
		'/bin/wast --verbose /tmp/java-zero-cpu.wast' 'exit "$$?"' | \
		"$(abspath $(WASM_RUNNER))" --vfs-root "$(VFS_ROOT)" --timeout-ms 60000 \
		--stage-file /tmp/java-zero-cpu.wasm 755 "$(JAVA_BUILD)/zero/cpu.wasm" \
		--stage-file /tmp/java-zero-cpu.wast 644 "$(REPO_ROOT)/src/vfs/root/test/system/java-runtime/zero-cpu.wast" \
		"$(VFS_ROOT)/usr/bin/bash" --norc

.PHONY: test-java-zero-budget
test-java-zero-budget: java-zero-configure aux-test-runner
	$(MAKE) -f "$(JAVA_DIR)/zero/probe.mk" SPEC="$(JAVA_BUILD)/zero/config/spec.gmk" JVM_VARIANT=zero \
		WASTE_PUBLIC_SOURCE="$(REPO_ROOT)/src/engine/test/java-runtime/zero-budget.cpp" \
		WASTE_PUBLIC_OUTPUT="$(JAVA_BUILD)/zero/budget.wasm" public-probe
	printf '%s\n' '/tmp/java-zero-budget.wasm > /tmp/java-zero-budget.bin' \
		'printf "%s\\n" "$$?" > /tmp/java-zero-budget-status' \
		'/bin/wast --verbose /tmp/java-zero-budget.wast' 'exit "$$?"' | \
		"$(abspath $(WASM_RUNNER))" --vfs-root "$(VFS_ROOT)" --timeout-ms 60000 \
		--stage-file /tmp/java-zero-budget.wasm 755 "$(JAVA_BUILD)/zero/budget.wasm" \
		--stage-file /tmp/java-zero-budget.wast 644 "$(REPO_ROOT)/src/vfs/root/test/system/java-runtime/zero-budget.wast" \
		"$(VFS_ROOT)/usr/bin/bash" --norc

.PHONY: test-java-zero-os-init
test-java-zero-os-init: java-zero-hotspot aux-test-runner
	$(MAKE) -f "$(JAVA_DIR)/zero/probe.mk" SPEC="$(JAVA_BUILD)/zero/config/spec.gmk" JVM_VARIANT=zero \
		WASTE_PUBLIC_SOURCE="$(REPO_ROOT)/src/engine/test/java-runtime/zero-os-init.cpp" \
		WASTE_PUBLIC_EXTRA_SOURCE="$(JAVA_BUILD)/zero/config/hotspot/variant-zero/libjvm/objs/bootstrap_waste.o" \
		WASTE_PUBLIC_SECOND_SOURCE="$(JAVA_BUILD)/zero/config/hotspot/variant-zero/libjvm/objs/osInfo.o" \
		WASTE_PUBLIC_OUTPUT="$(JAVA_BUILD)/zero/os-init.wasm" public-probe
	$(MAKE) -f "$(JAVA_DIR)/zero/probe.mk" SPEC="$(JAVA_BUILD)/zero/config/spec.gmk" JVM_VARIANT=zero \
		WASTE_PUBLIC_SOURCE="$(REPO_ROOT)/src/engine/test/java-runtime/zero-os-init-failure.cpp" \
		WASTE_PUBLIC_EXTRA_SOURCE="$(JAVA_BUILD)/zero/config/hotspot/variant-zero/libjvm/objs/bootstrap_waste.o" \
		WASTE_PUBLIC_SECOND_SOURCE="$(JAVA_BUILD)/zero/config/hotspot/variant-zero/libjvm/objs/osInfo.o" \
		WASTE_PUBLIC_OUTPUT="$(JAVA_BUILD)/zero/os-init-failure.wasm" public-probe
	$(MAKE) -f "$(JAVA_DIR)/zero/probe.mk" SPEC="$(JAVA_BUILD)/zero/config/spec.gmk" JVM_VARIANT=zero \
		WASTE_PUBLIC_SOURCE="$(REPO_ROOT)/src/engine/test/java-runtime/zero-posix-init.cpp" \
		WASTE_PUBLIC_EXTRA_SOURCE="$(JAVA_BUILD)/zero/config/hotspot/variant-zero/libjvm/objs/bootstrap_waste.o" \
		WASTE_PUBLIC_SECOND_SOURCE="$(JAVA_BUILD)/zero/config/hotspot/variant-zero/libjvm/objs/os_posix.o" \
		WASTE_PUBLIC_THIRD_SOURCE="$(JAVA_BUILD)/zero/config/hotspot/variant-zero/libjvm/objs/osInfo.o" \
		WASTE_PUBLIC_OUTPUT="$(JAVA_BUILD)/zero/posix-init.wasm" public-probe
	printf '%s\n' '/tmp/java-zero-os-init.wasm > /tmp/java-zero-os-init.bin' \
		'printf "%s\\n" "$$?" > /tmp/java-zero-os-init-status' \
		'/tmp/java-posix-init.wasm > /tmp/java-posix-init.bin' \
		'printf "%s\\n" "$$?" > /tmp/java-posix-init-status' \
		'/tmp/java-zero-os-init-failure.wasm page-zero > /tmp/os-init-page-zero-out' \
		'printf "%s\\n" "$$?" > /tmp/os-init-page-zero-status' \
		'/tmp/java-zero-os-init-failure.wasm page-invalid > /tmp/os-init-page-invalid-out' \
		'printf "%s\\n" "$$?" > /tmp/os-init-page-invalid-status' \
		'/tmp/java-zero-os-init-failure.wasm cpu-zero > /tmp/os-init-cpu-zero-out' \
		'printf "%s\\n" "$$?" > /tmp/os-init-cpu-zero-status' \
		'/bin/wast --verbose /tmp/java-zero-os-init.wast' 'exit "$$?"' | \
		"$(abspath $(WASM_RUNNER))" --vfs-root "$(VFS_ROOT)" --timeout-ms 60000 \
		--stage-file /tmp/java-zero-os-init.wasm 755 "$(JAVA_BUILD)/zero/os-init.wasm" \
		--stage-file /tmp/java-zero-os-init-failure.wasm 755 "$(JAVA_BUILD)/zero/os-init-failure.wasm" \
		--stage-file /tmp/java-posix-init.wasm 755 "$(JAVA_BUILD)/zero/posix-init.wasm" \
		--stage-file /tmp/java-zero-os-init.wast 644 "$(REPO_ROOT)/src/vfs/root/test/system/java-runtime/zero-os-init.wast" \
		"$(VFS_ROOT)/usr/bin/bash" --norc

.PHONY: test-java-zero-os-init2
test-java-zero-os-init2: java-zero-hotspot aux-test-runner
	$(MAKE) -f "$(JAVA_DIR)/zero/probe.mk" SPEC="$(JAVA_BUILD)/zero/config/spec.gmk" JVM_VARIANT=zero \
		WASTE_PUBLIC_SOURCE="$(REPO_ROOT)/src/engine/test/java-runtime/zero-os-init2.cpp" \
		WASTE_PUBLIC_EXTRA_SOURCE="$(JAVA_BUILD)/zero/config/hotspot/variant-zero/libjvm/objs/bootstrap2_waste.o" \
		WASTE_PUBLIC_LDFLAGS="-Wl,--wrap=getrlimit,--wrap=setrlimit" \
		WASTE_PUBLIC_OUTPUT="$(JAVA_BUILD)/zero/os-init2.wasm" public-probe
	printf '%s\n' '/tmp/java-zero-os-init2.wasm > /tmp/java-zero-os-init2.bin' \
		'printf "%s\\n" "$$?" > /tmp/java-zero-os-init2-status' \
		'/tmp/java-zero-os-init2.wasm exit > /tmp/java-zero-os-init2-exit' \
		'printf "%s\\n" "$$?" > /tmp/java-zero-os-init2-exit-status' \
		'/bin/wast --verbose /tmp/java-zero-os-init2.wast' 'exit "$$?"' | \
		"$(abspath $(WASM_RUNNER))" --vfs-root "$(VFS_ROOT)" --timeout-ms 60000 \
		--stage-file /tmp/java-zero-os-init2.wasm 755 "$(JAVA_BUILD)/zero/os-init2.wasm" \
		--stage-file /tmp/java-zero-os-init2.wast 644 "$(REPO_ROOT)/src/vfs/root/test/system/java-runtime/zero-os-init2.wast" \
		"$(VFS_ROOT)/usr/bin/bash" --norc

.PHONY: test-java-zero-jvm-path
test-java-zero-jvm-path: java-zero-hotspot aux-test-runner
	$(MAKE) -f "$(JAVA_DIR)/zero/probe.mk" SPEC="$(JAVA_BUILD)/zero/config/spec.gmk" JVM_VARIANT=zero \
		WASTE_PUBLIC_SOURCE="$(REPO_ROOT)/src/engine/test/java-runtime/zero-jvm-path.cpp" \
		WASTE_PUBLIC_EXTRA_SOURCE="$(JAVA_BUILD)/zero/config/hotspot/variant-zero/libjvm/objs/path_waste.o" \
		WASTE_PUBLIC_OUTPUT="$(JAVA_BUILD)/zero/jvm-path.wasm" public-probe
	printf '%s\n' '/tmp/java-jvm-path.wasm > /tmp/java-zero-jvm-path.bin' \
		'printf "%s\\n" "$$?" > /tmp/java-zero-jvm-path-status' \
		'/bin/wast --verbose /tmp/java-zero-jvm-path.wast' 'exit "$$?"' | \
		"$(abspath $(WASM_RUNNER))" --vfs-root "$(VFS_ROOT)" --timeout-ms 60000 \
		--stage-file /tmp/java-jvm-path.wasm 755 "$(JAVA_BUILD)/zero/jvm-path.wasm" \
		--stage-file /tmp/java-zero-jvm-path.wast 644 "$(REPO_ROOT)/src/vfs/root/test/system/java-runtime/zero-jvm-path.wast" \
		"$(VFS_ROOT)/usr/bin/bash" --norc

.PHONY: test-java-zero-java-home
test-java-zero-java-home: java-zero-hotspot aux-test-runner
	$(MAKE) -f "$(JAVA_DIR)/zero/probe.mk" SPEC="$(JAVA_BUILD)/zero/config/spec.gmk" JVM_VARIANT=zero \
		WASTE_PUBLIC_SOURCE="$(REPO_ROOT)/src/engine/test/java-runtime/zero-java-home.cpp" \
		WASTE_PUBLIC_EXTRA_SOURCE="$(JAVA_BUILD)/zero/config/hotspot/variant-zero/libjvm/objs/javaHome_waste.o" \
		WASTE_PUBLIC_OUTPUT="$(JAVA_BUILD)/zero/java-home.wasm" public-probe
	$(MAKE) -f "$(JAVA_DIR)/zero/probe.mk" SPEC="$(JAVA_BUILD)/zero/config/spec.gmk" JVM_VARIANT=zero \
		WASTE_PUBLIC_SOURCE="$(REPO_ROOT)/src/engine/test/java-runtime/zero-java-properties.cpp" \
		WASTE_PUBLIC_EXTRA_SOURCE="$(JAVA_BUILD)/zero/config/hotspot/variant-zero/libjvm/objs/properties_waste.o" \
		WASTE_PUBLIC_SECOND_SOURCE="$(JAVA_BUILD)/zero/config/hotspot/variant-zero/libjvm/objs/javaHome_waste.o" \
		WASTE_PUBLIC_OUTPUT="$(JAVA_BUILD)/zero/java-properties.wasm" public-probe
	$(MAKE) -f "$(JAVA_DIR)/zero/probe.mk" SPEC="$(JAVA_BUILD)/zero/config/spec.gmk" JVM_VARIANT=zero \
		WASTE_PUBLIC_SOURCE="$(REPO_ROOT)/src/engine/test/java-runtime/zero-java-boot.cpp" \
		WASTE_PUBLIC_EXTRA_SOURCE="$(JAVA_BUILD)/zero/config/hotspot/variant-zero/libjvm/objs/os.o" \
		WASTE_PUBLIC_SECOND_SOURCE="$(JAVA_BUILD)/zero/config/hotspot/variant-zero/libjvm/objs/os_posix.o" \
		WASTE_PUBLIC_OUTPUT="$(JAVA_BUILD)/zero/java-boot.wasm" public-probe
	printf '%s\n' '/tmp/java-home.wasm > /tmp/java-home.bin' \
		'printf "%s\\n" "$$?" > /tmp/java-home-status' \
		'/tmp/java-props.wasm > /tmp/java-properties.bin' \
		'printf "%s\\n" "$$?" > /tmp/java-properties-status' \
		'/tmp/java-boot.wasm > /tmp/java-boot.bin' \
		'printf "%s\\n" "$$?" > /tmp/java-boot-status' \
		'/bin/wast --verbose /tmp/java-home.wast' 'exit "$$?"' | \
		"$(abspath $(WASM_RUNNER))" --vfs-root "$(VFS_ROOT)" --timeout-ms 60000 \
		--stage-file /tmp/java-home.wasm 755 "$(JAVA_BUILD)/zero/java-home.wasm" \
		--stage-file /tmp/java-props.wasm 755 "$(JAVA_BUILD)/zero/java-properties.wasm" \
		--stage-file /tmp/java-boot.wasm 755 "$(JAVA_BUILD)/zero/java-boot.wasm" \
		--stage-file /tmp/java-home.wast 644 "$(REPO_ROOT)/src/vfs/root/test/system/java-runtime/zero-java-home.wast" \
		"$(VFS_ROOT)/usr/bin/bash" --norc

.PHONY: test-java-zero-memory-info
test-java-zero-memory-info: java-zero-hotspot aux-test-runner
	$(MAKE) -f "$(JAVA_DIR)/zero/probe.mk" SPEC="$(JAVA_BUILD)/zero/config/spec.gmk" JVM_VARIANT=zero \
		WASTE_PUBLIC_SOURCE="$(REPO_ROOT)/src/engine/test/java-runtime/zero-memory-info.cpp" \
		WASTE_PUBLIC_EXTRA_SOURCE="$(JAVA_BUILD)/zero/config/hotspot/variant-zero/libjvm/objs/memoryInfo_waste.o" \
		WASTE_PUBLIC_OUTPUT="$(JAVA_BUILD)/zero/memory-info.wasm" public-probe
	$(MAKE) -f "$(JAVA_DIR)/zero/probe.mk" SPEC="$(JAVA_BUILD)/zero/config/spec.gmk" JVM_VARIANT=zero \
		WASTE_PUBLIC_SOURCE="$(REPO_ROOT)/src/engine/test/java-runtime/zero-memory-info-failure.cpp" \
		WASTE_PUBLIC_EXTRA_SOURCE="$(JAVA_BUILD)/zero/config/hotspot/variant-zero/libjvm/objs/memoryInfo_waste.o" \
		WASTE_PUBLIC_OUTPUT="$(JAVA_BUILD)/zero/memory-info-failure.wasm" public-probe
	printf '%s\n' '/tmp/java-memory-info.wasm > /tmp/java-memory-info.bin' \
		'printf "%s\\n" "$$?" > /tmp/java-memory-info-status' \
		'/tmp/java-memory-info-failure.wasm > /tmp/java-memory-info-failure.bin' \
		'printf "%s\\n" "$$?" > /tmp/java-memory-info-failure-status' \
		'/bin/wast --verbose /tmp/java-memory-info.wast' 'exit "$$?"' | \
		"$(abspath $(WASM_RUNNER))" --vfs-root "$(VFS_ROOT)" --timeout-ms 60000 \
		--stage-file /tmp/java-memory-info.wasm 755 "$(JAVA_BUILD)/zero/memory-info.wasm" \
		--stage-file /tmp/java-memory-info-failure.wasm 755 "$(JAVA_BUILD)/zero/memory-info-failure.wasm" \
		--stage-file /tmp/java-memory-info.wast 644 "$(REPO_ROOT)/src/vfs/root/test/system/java-runtime/zero-memory-info.wast" \
		--max-memory-pages 128 --env WASTE_TEST_MEMORY_PAGES=128 \
		"$(VFS_ROOT)/usr/bin/bash" --norc

.PHONY: test-java-zero-os-files
test-java-zero-os-files: java-zero-hotspot aux-test-runner
	$(MAKE) -f "$(JAVA_DIR)/zero/probe.mk" SPEC="$(JAVA_BUILD)/zero/config/spec.gmk" JVM_VARIANT=zero \
		WASTE_PUBLIC_SOURCE="$(REPO_ROOT)/src/engine/test/java-runtime/zero-os-files.cpp" \
		WASTE_PUBLIC_EXTRA_SOURCE="$(JAVA_BUILD)/zero/config/hotspot/variant-zero/libjvm/objs/files_waste.o" \
		WASTE_PUBLIC_OUTPUT="$(JAVA_BUILD)/zero/os-files.wasm" public-probe
	printf '%s\n' '/tmp/java-zero-os-files.wasm > /tmp/java-zero-os-files.bin' \
		'printf "%s\\n" "$$?" > /tmp/java-zero-os-files-status.txt' \
		'/bin/wast --verbose /tmp/java-zero-os-files.wast' 'exit "$$?"' | \
		"$(abspath $(WASM_RUNNER))" --vfs-root "$(VFS_ROOT)" --timeout-ms 60000 \
		--stage-file /tmp/java-zero-os-files.wasm 755 "$(JAVA_BUILD)/zero/os-files.wasm" \
		--stage-file /tmp/java-zero-os-files.wast 644 "$(REPO_ROOT)/src/vfs/root/test/system/java-runtime/zero-os-files.wast" \
		"$(VFS_ROOT)/usr/bin/bash" --norc

.PHONY: test-java-zero-os-library
test-java-zero-os-library: java-zero-hotspot test-java-zero-lookup aux-test-runner
	$(MAKE) -f "$(JAVA_DIR)/zero/probe.mk" SPEC="$(JAVA_BUILD)/zero/config/spec.gmk" JVM_VARIANT=zero \
		WASTE_PUBLIC_SOURCE="$(REPO_ROOT)/src/engine/test/java-runtime/zero-os-library.cpp" \
		WASTE_PUBLIC_EXTRA_SOURCE="$(JAVA_BUILD)/zero/config/hotspot/variant-zero/libjvm/objs/library_waste.o" \
		WASTE_PUBLIC_OUTPUT="$(JAVA_BUILD)/zero/os-library.wasm" public-probe
	printf '%s\n' '/tmp/java-zero-os-library.wasm > /tmp/java-zero-os-library.bin' \
		'printf "%s\\n" "$$?" > /tmp/java-zero-os-library-status.txt' \
		'/bin/wast --verbose /tmp/java-zero-os-library.wast' 'exit "$$?"' | \
		"$(abspath $(WASM_RUNNER))" --vfs-root "$(VFS_ROOT)" --timeout-ms 60000 \
		--stage-file /tmp/java-zero-os-library.wasm 755 "$(JAVA_BUILD)/zero/os-library.wasm" \
		--stage-file /tmp/java-zero-lookup.so.wasm 644 "$(JAVA_BUILD)/zero/lookup-probes/provider.wasm" \
		--stage-file /tmp/java-zero-os-library.wast 644 "$(REPO_ROOT)/src/vfs/root/test/system/java-runtime/zero-os-library.wast" \
		"$(VFS_ROOT)/usr/bin/bash" --norc

.PHONY: test-java-zero-cxx-abi
test-java-zero-cxx-abi: java-zero-hotspot aux-test-runner
	$(MAKE) -f "$(JAVA_DIR)/zero/probe.mk" SPEC="$(JAVA_BUILD)/zero/config/spec.gmk" JVM_VARIANT=zero \
		WASTE_PUBLIC_SOURCE="$(REPO_ROOT)/src/engine/test/java-runtime/zero-cxx-abi.cpp" \
		WASTE_PUBLIC_EXTRA_SOURCE="$(JAVA_BUILD)/zero/config/hotspot/variant-zero/libjvm/objs/cxxabi_waste.o" \
		WASTE_PUBLIC_OUTPUT="$(JAVA_BUILD)/zero/cxx-abi.wasm" public-probe
	printf '%s\n' '/tmp/java-zero-cxx-abi.wasm > /tmp/java-zero-cxx-abi.bin' \
		'printf "%s\\n" "$$?" > /tmp/java-zero-cxx-abi-status.txt' \
		'/tmp/java-zero-cxx-abi.wasm pure > /tmp/cxx-pure-output' \
		'printf "%s\\n" "$$?" > /tmp/cxx-pure-status' \
		'/tmp/java-zero-cxx-abi.wasm deleted > /tmp/cxx-deleted-output' \
		'printf "%s\\n" "$$?" > /tmp/cxx-deleted-status' \
		'/bin/wast --verbose /tmp/java-zero-cxx-abi.wast' 'exit "$$?"' | \
		"$(abspath $(WASM_RUNNER))" --vfs-root "$(VFS_ROOT)" --timeout-ms 60000 \
		--stage-file /tmp/java-zero-cxx-abi.wasm 755 "$(JAVA_BUILD)/zero/cxx-abi.wasm" \
		--stage-file /tmp/java-zero-cxx-abi.wast 644 "$(REPO_ROOT)/src/vfs/root/test/system/java-runtime/zero-cxx-abi.wast" \
		"$(VFS_ROOT)/usr/bin/bash" --norc
