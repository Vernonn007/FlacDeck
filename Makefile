#---------------------------------------------------------------------------------
# FlacDeck - PSL1GHT homebrew. Needs the ps3dev toolchain + PSL1GHT installed
# (PS3DEV and PSL1GHT env vars set). Build: `make`   Package: `make pkg`
#---------------------------------------------------------------------------------
ifeq ($(strip $(PSL1GHT)),)
$(error "Please set PSL1GHT in your environment. export PSL1GHT=<path>")
endif

include $(PSL1GHT)/ppu_rules

TARGET   := flacdeck
BUILD    := build
SOURCES  := source source/bearssl
INCLUDES := include

TITLE    := FlacDeck
APPID    := FLAC00001
CONTENTID := UP0001-$(APPID)_00-0000000000000000
ICON0    := $(CURDIR)/ICON0.PNG
SFOXML   := $(CURDIR)/sfo.xml

CFLAGS   = -O3 -Wall -mcpu=cell -maltivec -Wno-stringop-truncation -Wno-format-truncation $(MACHDEP) $(INCLUDE) -DFD_PS3
LDFLAGS  = $(MACHDEP) -Wl,-Map,$(notdir $@).map

LIBS     := -lnet -lrsx -lgcm_sys -lio -laudio -lsysutil -lrt -llv2 -lsysmodule -lm

ifneq ($(BUILD),$(notdir $(CURDIR)))

export OUTPUT  := $(CURDIR)/$(TARGET)
export VPATH   := $(foreach dir,$(SOURCES),$(CURDIR)/$(dir))
export BUILDDIR := $(CURDIR)/$(BUILD)
export DEPSDIR := $(BUILDDIR)

CFILES   := $(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.c)))
export OFILES := $(CFILES:.c=.o)
export INCLUDE := $(foreach dir,$(INCLUDES),-I$(CURDIR)/$(dir)) \
                  $(foreach dir,$(SOURCES),-I$(CURDIR)/$(dir)) -I$(PORTLIBS)/include -I$(PSL1GHT)/ppu/include \
                  -I$(PSL1GHT)/ppu/include/simdmath -I$(BUILDDIR)
export LIBPATHS := -L$(PORTLIBS)/lib -L$(PSL1GHT)/ppu/lib
export LD := $(CC)

.PHONY: $(BUILD) clean pkg run

$(BUILD):
	@[ -d $@ ] || mkdir -p $@
	@$(MAKE) --no-print-directory -C $(BUILD) -f $(CURDIR)/Makefile

clean:
	@echo clean ...
	@rm -rf $(BUILD) $(OUTPUT).elf $(OUTPUT).self $(OUTPUT).a $(OUTPUT)*.pkg

pkg: $(BUILD)
	@echo Creating PKG ...
	@mkdir -p $(BUILD)/pkg/USRDIR
	@cp $(ICON0) $(BUILD)/pkg/ICON0.PNG
	@cp $(CURDIR)/PIC0.PNG $(CURDIR)/PIC1.PNG $(BUILD)/pkg/
	@cp config.txt.example $(BUILD)/pkg/USRDIR/config.txt
	@mkdir -p $(BUILD)/pkg/USRDIR/music
	@# Same steps as PSL1GHT's own rules: strip, then sprxlinker (fixes up the
	@# imports of the PS3 system libraries; without it the app dies on its first
	@# system call), then sign.
	@$(STRIP) $(OUTPUT).elf -o $(BUILD)/pkg.elf
	@$(SPRX) $(BUILD)/pkg.elf
	@$(SELF_NPDRM) $(BUILD)/pkg.elf $(BUILD)/pkg/USRDIR/EBOOT.BIN $(CONTENTID) > /dev/null
	@$(SFO) --title "$(TITLE)" --appid "$(APPID)" -f $(SFOXML) $(BUILD)/pkg/PARAM.SFO
	@$(PKG) --contentid $(CONTENTID) $(BUILD)/pkg/ $(OUTPUT).pkg > /dev/null
	@echo "Done: $(notdir $(OUTPUT)).pkg (imports linked)"

else

DEPENDS := $(OFILES:.o=.d)

$(OUTPUT).elf: $(OFILES)
-include $(DEPENDS)

endif
