# Game 1: PONG — PS3 game build

.SUFFIXES:

ifeq ($(strip $(PSL1GHT)),)
$(error Please set PSL1GHT in your environment)
endif

include $(PSL1GHT)/ppu_rules

# Never use the runner's native /usr/bin/ld; PS3 flags such as -mhard-float
# must be handled by the PS3 PPU compiler/linker driver.
export LD := $(CC)

TARGET    := game1
BUILD     := build
SOURCES   := source
INCLUDES  := vendor/tiny3D/lib/include
PKGFILES  := data

TITLE     := GAME 1 - PONG
APPID     := PONG00001
CONTENTID := UP0001-$(APPID)_00-0000000000000000

CFLAGS   = -Wall -O2 -std=gnu99 -mcpu=cell $(MACHDEP) $(INCLUDE)
CXXFLAGS = -Wall -O2 -std=gnu++11 -mcpu=cell $(MACHDEP) $(INCLUDE)
LDFLAGS := $(MACHDEP) -Wl,-Map,$(TARGET).map

LIBS := -ltiny3d -lrsx -lgcm_sys -lio -lsysutil -lrt -llv2 -lm
LIBPATHS := -L$(PORTLIBS)/lib $(LIBPSL1GHT_LIB)

ifneq ($(BUILD),$(notdir $(CURDIR)))

export OUTPUT := $(CURDIR)/$(TARGET)
export VPATH := $(CURDIR)/$(SOURCES)
export DEPSDIR := $(CURDIR)/$(BUILD)
export BUILDDIR := $(CURDIR)/$(BUILD)
export OFILES := $(notdir $(patsubst %.cpp,%.o,$(wildcard $(SOURCES)/*.cpp)))
export INCLUDE := $(foreach dir,$(INCLUDES),-I$(CURDIR)/$(dir)) $(LIBPSL1GHT_INC) -I$(CURDIR)/$(BUILD)

.PHONY: all $(BUILD) clean pkg

all: $(BUILD)

$(BUILD):
	@mkdir -p $@
	@$(MAKE) --no-print-directory -C $(BUILD) -f $(CURDIR)/Makefile

pkg: | $(BUILD)
	@$(MAKE) --no-print-directory -C $(BUILD) -f $(CURDIR)/Makefile $(OUTPUT).pkg PKGFILES="$(abspath $(PKGFILES))"

clean:
	@rm -rf $(BUILD) $(OUTPUT).elf $(OUTPUT).self $(OUTPUT).fake.self $(OUTPUT).pkg $(OUTPUT).gnpdrm.pkg $(TARGET).map

else

DEPENDS := $(OFILES:.o=.d)

$(OUTPUT).elf: $(OFILES)
$(OUTPUT).self: $(OUTPUT).elf

-include $(DEPENDS)

endif
