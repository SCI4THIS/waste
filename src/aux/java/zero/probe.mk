# Reuse the actual configured HotSpot target flags and feature selection.
include $(SPEC)
include $(TOPDIR)/make/common/MakeBase.gmk
include $(TOPDIR)/make/hotspot/HotspotCommon.gmk
include $(TOPDIR)/make/hotspot/lib/JvmFeatures.gmk
include $(TOPDIR)/make/hotspot/lib/JvmFlags.gmk

# Account for upstream release-mode headers when compiling the VM adapter alone.
SIGNAL_WARNINGS := -Wno-ignored-qualifiers -Wno-sometimes-uninitialized \
    -Wno-unused-parameter -Wno-unused-private-field -Wno-unused-variable \
    -Wno-unknown-pragmas

.PHONY: jvm-link
jvm-link:
	$(CXX) $(JVM_CFLAGS) -O2 -Werror -Wno-unknown-pragmas -Wno-unused-parameter \
		"$(WASTE_JVM_LINK_SOURCE)" "$(WASTE_JVM_ARCHIVE)" \
		"$(WASTE_JIMAGE_ARCHIVE)" "$(WASTE_ZIP_ARCHIVE)" "$(WASTE_JAVA_ARCHIVE)" \
		$(WASTE_CXX_ARCHIVES) "$(WASTE_FFI_ARCHIVE)" \
		"$(WASTE_JVM_ARCHIVE)" "$(WASTE_JIMAGE_ARCHIVE)" "$(WASTE_ZIP_ARCHIVE)" \
		"$(WASTE_JAVA_ARCHIVE)" $(WASTE_CXX_ARCHIVES) \
		-Wl,--error-limit=0 -o "$(WASTE_JVM_LINK_OUTPUT)"

.PHONY: bootstrap
bootstrap:
	$(CXX) $(JVM_CFLAGS) -O2 -Werror -Wno-unknown-pragmas -Wno-unused-parameter \
		"$(WASTE_PROBE_SOURCE)" -o "$(WASTE_PROBE_OUTPUT)"
	$(CXX) $(JVM_CFLAGS) -O2 -Werror -Wno-unknown-pragmas -Wno-unused-parameter \
		-DWASTE_ZERO_MAIN_NO_ARGS "$(WASTE_PROBE_SOURCE)" -o "$(WASTE_PROBE_ZERO_OUTPUT)"

.PHONY: signal-object signal-core
signal-object:
	$(CXX) $(JVM_CFLAGS) -O1 -Werror $(SIGNAL_WARNINGS) \
		-c "$(WASTE_SIGNAL_VM_SOURCE)" -o "$(WASTE_SIGNAL_VM_OBJECT)"

signal-core:
	$(CXX) $(JVM_CFLAGS) -O2 -Werror -Wno-unknown-pragmas -Wno-unused-parameter \
		"$(WASTE_SIGNAL_PROBE_SOURCE)" "$(WASTE_SIGNAL_CORE_SOURCE)" -o "$(WASTE_SIGNAL_PROBE_OUTPUT)"

.PHONY: public-probe memory-object error-objects thread-object primitive-objects
primitive-objects:
	$(CXX) $(JVM_CFLAGS) -O2 -Werror $(SIGNAL_WARNINGS) \
		-c "$(TOPDIR)/src/hotspot/os_cpu/waste_zero/copy_waste_zero.cpp" -o "$(WASTE_COPY_VM_OBJECT)"
	$(CXX) $(JVM_CFLAGS) -O2 -Werror $(SIGNAL_WARNINGS) \
		-c "$(TOPDIR)/src/hotspot/os_cpu/waste_zero/spin_waste_zero.cpp" -o "$(WASTE_SPIN_VM_OBJECT)"

thread-object:
	$(CXX) $(JVM_CFLAGS) -O1 -Werror $(SIGNAL_WARNINGS) \
		-c "$(TOPDIR)/src/hotspot/os/waste/threads_waste.cpp" -o "$(WASTE_THREAD_VM_OBJECT)"

error-objects:
	$(CXX) $(JVM_CFLAGS) -O1 -Werror $(SIGNAL_WARNINGS) \
		-c "$(TOPDIR)/src/hotspot/os/waste/vmError_waste.cpp" -o "$(WASTE_ERROR_VM_OBJECT)"
	$(CXX) $(JVM_CFLAGS) -O1 -Werror $(SIGNAL_WARNINGS) \
		-c "$(TOPDIR)/src/hotspot/os/waste/signals_waste.cpp" -o "$(WASTE_ERROR_SIGNAL_OBJECT)"

memory-object:
	$(CXX) $(JVM_CFLAGS) -O1 -Werror $(SIGNAL_WARNINGS) \
		-c "$(TOPDIR)/src/hotspot/os/waste/memory_waste.cpp" -o "$(WASTE_MEMORY_VM_OBJECT)"

public-probe:
	$(CXX) $(JVM_CFLAGS) -O2 -Werror -Wno-unknown-pragmas -Wno-unused-parameter \
		"$(WASTE_PUBLIC_SOURCE)" $(if $(WASTE_PUBLIC_EXTRA_SOURCE),"$(WASTE_PUBLIC_EXTRA_SOURCE)") \
		$(if $(WASTE_PUBLIC_SECOND_SOURCE),"$(WASTE_PUBLIC_SECOND_SOURCE)") \
		$(if $(WASTE_PUBLIC_THIRD_SOURCE),"$(WASTE_PUBLIC_THIRD_SOURCE)") $(WASTE_PUBLIC_LDFLAGS) -o "$(WASTE_PUBLIC_OUTPUT)"
