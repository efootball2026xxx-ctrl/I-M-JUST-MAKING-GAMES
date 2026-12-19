# Game 2 - 2D PS3 game build
# The game logic is kept in one file: source/main.c

.SUFFIXES:

ifeq ($(strip $(PSL1GHT)),)
$(error Please set PSL1GHT in your environment)
endif

include $(PSL1GHT)/ppu_rules

# Use the PS3 compiler driver for linking, never the host Linux linker.
export LD := $(CC)

TARGET    := game2
BUILD     := build
SOURCES   := source
INCLUDES  := vendor/tiny3D/lib/include
PKGFILES  := data

TITLE     := GAME 2 2D
APPID     := GAME20001
CONTENTID := UP0001-$(APPID)_00-0000000000000000

CFLAGS   = -Wall -O2 -std=gnu99 -mcpu=cell $(MACHDEP) $(INCLUDE)
CXXFLAGS = $(CFLAGS)
LDFLAGS  := $(MACHDEP) -Wl,-Map,$(TARGET).map
LIBS     := -ltiny3d -lrsx -lgcm_sys -lio -lsysutil -lrt -llv2 -lm
LIBPATHS := -L$(PORTLIBS)/lib $(LIBPSL1GHT_LIB)

ifneq ($(BUILD),$(notdir $(CURDIR)))

export OUTPUT  := $(CURDIR)/$(TARGET)
export VPATH   := $(CURDIR)/$(SOURCES)
export DEPSDIR := $(CURDIR)/$(BUILD)
export BUILDDIR := $(CURDIR)/$(BUILD)
export OFILES  := $(notdir $(patsubst %.c,%.o,$(wildcard $(SOURCES)/*.c)))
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
