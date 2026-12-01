PLANTUML_DIR := $(AUX_DIR)/plantuml
PLANTUML_BUILD := $(abspath $(BUILD_DIR)/plantuml)
PLANTUML_BUILDER := $(PLANTUML_DIR)/build.py

.PHONY: plantuml-source plantuml plantuml-jar install-plantuml test-plantuml-runtime test-plantuml-activity-render test-plantuml-class-render test-plantuml-graphviz-class-render test-plantuml-class-browser test-plantuml-graphviz-class-browser test-plantuml-activity-browser
PLANTUML_CLASS_TIMEOUT_MS ?= 600000
plantuml-source:
	$(PYTHON) "$(PLANTUML_BUILDER)" stage --build-dir "$(PLANTUML_BUILD)"

plantuml plantuml-jar:
	$(PYTHON) "$(PLANTUML_BUILDER)" build --build-dir "$(PLANTUML_BUILD)"

install-plantuml: plantuml-jar
	flock "$(BUILD_DIR)/.vfs-install.lock" bash -c 'set -eu; \
		install -D -m 644 "$$2" "$$1/usr/share/plantuml/plantuml.jar"; \
		install -D -m 755 "$$3" "$$1/usr/bin/plantuml"; \
		install -D -m 644 "$$4/LICENSE" "$$1/usr/share/licenses/plantuml/LICENSE"' \
		-- "$(VFS_ROOT)" "$(PLANTUML_BUILD)/plantuml.jar" \
		"$(PLANTUML_DIR)/plantuml" "$(PLANTUML_BUILD)/repository"

test-plantuml-runtime: install-plantuml aux-test-runner
	$(PYTHON) "$(PLANTUML_DIR)/test_runtime.py" \
		--runner "$(abspath $(WASM_RUNNER))" --vfs-root "$(VFS_ROOT)" \
		--plantuml-jar "$(PLANTUML_BUILD)/plantuml.jar" \
		--build-dir "$(PLANTUML_BUILD)/test"

test-plantuml-activity-render: install-plantuml aux-test-runner
	$(PYTHON) "$(PLANTUML_DIR)/test_runtime.py" \
		--runner "$(abspath $(WASM_RUNNER))" --vfs-root "$(VFS_ROOT)" \
		--plantuml-jar "$(PLANTUML_BUILD)/plantuml.jar" \
		--build-dir "$(PLANTUML_BUILD)/test" --activity-only

test-plantuml-class-render: java-plantuml-runtime-package install-plantuml aux-test-runner
	$(PYTHON) "$(JAVA_DIR)/stage_command_vfs.py" \
		--runtime-package "$(JAVA_PLANTUML_RUNTIME_PACKAGE)" --output "$(JAVA_COMMAND_VFS)"
	$(PYTHON) "$(PLANTUML_DIR)/test_class_render.py" \
		--runner "$(abspath $(WASM_RUNNER))" --vfs-root "$(JAVA_COMMAND_VFS)" \
		--timeout-ms "$(PLANTUML_CLASS_TIMEOUT_MS)"

test-plantuml-graphviz-class-render: java-plantuml-runtime-package install-plantuml aux-test-runner
	$(PYTHON) "$(JAVA_DIR)/stage_command_vfs.py" \
		--runtime-package "$(JAVA_PLANTUML_RUNTIME_PACKAGE)" --output "$(JAVA_COMMAND_VFS)"
	$(PYTHON) "$(PLANTUML_DIR)/test_class_render.py" \
		--runner "$(abspath $(WASM_RUNNER))" --vfs-root "$(JAVA_COMMAND_VFS)" \
		--timeout-ms "$(PLANTUML_CLASS_TIMEOUT_MS)" --layout graphviz

test-plantuml-class-browser: java-command-package
	$(MAKE) -C "$(REPO_ROOT)/src/html-rt" wast-browser
	bash "$(REPO_ROOT)/src/html-rt/tools/build.sh" bash \
		--wasm "$(REPO_ROOT)/build/html-rt/waste-wast.wasm" \
		--vfs-root "$(JAVA_COMMAND_VFS)" --output "$(JAVA_PLANTUML_PAGE)"
	node "$(REPO_ROOT)/src/html-rt/test/offline-browser.cjs" \
		--page=bash --plantuml-class "$(JAVA_PLANTUML_PAGE)"

test-plantuml-graphviz-class-browser: java-command-package
	$(MAKE) -C "$(REPO_ROOT)/src/html-rt" wast-browser
	bash "$(REPO_ROOT)/src/html-rt/tools/build.sh" bash \
		--wasm "$(REPO_ROOT)/build/html-rt/waste-wast.wasm" \
		--vfs-root "$(JAVA_COMMAND_VFS)" --output "$(JAVA_PLANTUML_PAGE)"
	node "$(REPO_ROOT)/src/html-rt/test/offline-browser.cjs" \
		--page=bash --plantuml-graphviz-class "$(JAVA_PLANTUML_PAGE)"

test-plantuml-activity-browser: test-plantuml-activity-render java-command-package
	$(MAKE) -C "$(REPO_ROOT)/src/html-rt" wast-browser
	bash "$(REPO_ROOT)/src/html-rt/tools/build.sh" bash \
		--wasm "$(REPO_ROOT)/build/html-rt/waste-wast.wasm" \
		--vfs-root "$(JAVA_COMMAND_VFS)" --output "$(JAVA_PLANTUML_PAGE)"
	node "$(REPO_ROOT)/src/html-rt/test/offline-browser.cjs" \
		--page=bash --plantuml-activity "$(JAVA_PLANTUML_PAGE)"
