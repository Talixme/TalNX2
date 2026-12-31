# talnx2.ovl. included at the end of nx2-imgui's Makefile
OVL_VERSION := $(shell sed -n 's/.*AppVersion\[\] = "\(.*\)".*/\1/p' plugins/talnx2/main.cpp)
build/overlay/talnx2_ovl.elf: $(call objects,overlay,$(wildcard src/ultrahand/*.cpp) $(patsubst %,src/overlay/%.cpp,input mouse plugin_picture plugins screen system) $(patsubst %,src/plugin/%.cpp,log session) $(COMMON) $(IMGUI))
	$(CXX) $(LDFLAGS) $^ -lounce_core -lm -o $@
build/overlay/talnx2_ovl.nacp: plugins/talnx2/main.cpp
	nacptool --create "TalNX2" "Talixme" "$(OVL_VERSION)" $@
# ultrahand and its loader only open what ends with this
talnx2.ovl: build/overlay/talnx2_ovl.elf build/overlay/talnx2_ovl.nacp
	elf2nro $< $@ --nacp=build/overlay/talnx2_ovl.nacp
	printf ULTR2 >> $@
