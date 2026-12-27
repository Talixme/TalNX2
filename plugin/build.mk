# included at the end of nx2-imgui's Makefile
TAL_ID := 0x74616c6e78322d68656c706572303031
build/overlay/talnx2_helper.elf: $(wildcard plugins/talnx2/helper/*) plugins/talnx2/tal_link.h $(MODULE)
	@mkdir -p $(@D)
	$(CXX) $(MODULE_FLAGS) $(MODULE_LINK) -I$(PORTLIBS_SWITCH2)/include -I$(LIBNX)/include -std=gnu++20 -O3 -Wl,-init=HelperInit -Wl,--build-id=$(TAL_ID) \
		$(filter-out %/inject.cpp,$(filter %.s %.cpp,$^)) -L$(LIBNX)/lib -lounce_core -lc -lgcc -o $@
build/overlay/talnx2_helper.nso: build/overlay/talnx2_helper.elf
	elf2nso $< $@
build/overlay/plugins/talnx2/helper_file.o: CPPFLAGS += --embed-dir=build/overlay
build/overlay/plugins/talnx2/helper_file.o: build/overlay/talnx2_helper.nso
# downloads work like in the example
build/overlay/talnx2.elf: $(call objects,overlay,$(HTTP))
build/overlay/plugins/talnx2/online.o: CPPFLAGS += -Iexamples/app/download
talnx2.nso: build/overlay/talnx2.elf
	elf2nso $< $@
build/overlay/talnx2_nxh.elf: $(wildcard plugins/talnx2/helper/*) plugins/talnx2/tal_link.h Makefile
	@mkdir -p $(@D)
	$(CXX) $(MODULE_FLAGS) -DTAL_NXH -nostdlib -shared -Wl,-T,plugins/talnx2/helper/nxh.ld -Wl,-Bsymbolic -Wl,--gc-sections -Wl,-z,text -Wl,-z,defs -Wl,--hash-style=sysv -Wl,--exclude-libs=ALL \
		-I$(PORTLIBS_SWITCH2)/include -I$(LIBNX)/include -std=gnu++20 -O3 $(filter-out %/inject.cpp,$(filter %.cpp %.s,$^)) -L$(LIBNX)/lib -lounce_core -lc -lgcc -o $@
build/overlay/talnx2.nxh: build/overlay/talnx2_nxh.elf
	python3 plugins/talnx2/helper/make_nxh.py $< $@
build/overlay/plugins/talnx2/helper_file.o: build/overlay/talnx2.nxh build/overlay/talnx2_inject.bin
build/overlay/talnx2_inject.elf: plugins/talnx2/helper/inject.cpp plugins/talnx2/helper/inject.ld plugins/talnx2/inject.h
	@mkdir -p $(@D)
	$(CXX) $(MODULE_FLAGS) -Os -ffunction-sections -fno-tree-loop-distribute-patterns -fno-stack-protector -mgeneral-regs-only -nostdlib -static -no-pie -Wl,-T,plugins/talnx2/helper/inject.ld -Wl,--gc-sections -Wl,-u,InjectStart -Wl,--build-id=none \
		-I$(PORTLIBS_SWITCH2)/include -I$(LIBNX)/include -std=gnu++20 $< -o $@
build/overlay/talnx2_inject.bin: build/overlay/talnx2_inject.elf
	$(patsubst %-g++,%-objcopy,$(CXX)) -O binary $< $@
