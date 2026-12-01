# Shared generated compiler inputs, consumed only by the private thread gate.
JAVA_TLS_FIXTURE_DIR := $(ENGINE_BUILD_DIR)/test/tls-context
JAVA_TLS_FIXTURE_HEADER := $(JAVA_TLS_FIXTURE_DIR)/tls-context-fixtures.h

$(JAVA_TLS_FIXTURE_HEADER): $(ENGINE_DIR)/test/java-runtime/tls-context-fixtures.py \
		$(ENGINE_DIR)/test/java-runtime/tls-context-fixtures.mk \
		$(ENGINE_DIR)/../vfs/root/test/system/java-runtime/tls-context.c
	python3 "$(ENGINE_DIR)/test/java-runtime/tls-context-fixtures.py" \
		--output "$@" --cc clang --ld "$(WASM_LD)"
