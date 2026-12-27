#---------------------------------------------------------------------------------
# The program inside the shortcuts that NewBrew creates. "make install" builds it and puts
# exefs/main (NSO) and exefs/main.npdm in romfs/loader; the app itself never builds it.
#---------------------------------------------------------------------------------
.SUFFIXES:
#---------------------------------------------------------------------------------

ifeq ($(strip $(DEVKITPRO)),)
$(error "Please set DEVKITPRO in your environment. export DEVKITPRO=<path to>/devkitpro")
endif

TOPDIR ?= $(CURDIR)
include $(DEVKITPRO)/libnx/switch_rules

TARGET		:=	hbl
BUILD		:=	build
SOURCES		:=	source
INCLUDES	:=	include
VERSION		:=	3.0.0

#---------------------------------------------------------------------------------
# options for code generation
#---------------------------------------------------------------------------------
ARCH	:=	-march=armv8-a+crc+crypto -mtune=cortex-a57 -mtp=soft -fPIE

CFLAGS	:=	-g -Wall -O2 -ffunction-sections \
			$(ARCH) $(DEFINES) -DVERSION=\"$(VERSION)\"

CFLAGS	+=	$(INCLUDE) -D__SWITCH__ -std=gnu11

ASFLAGS	:=	-g $(ARCH)
LDFLAGS	=	-specs=$(DEVKITPRO)/libnx/switch.specs -g $(ARCH) -Wl,-Map,$(notdir $*.map) -Wl,-wrap,exit

LIBS	:= -lnx

LIBDIRS	:= $(PORTLIBS) $(LIBNX)

#---------------------------------------------------------------------------------
ifneq ($(BUILD),$(notdir $(CURDIR)))
#---------------------------------------------------------------------------------

export OUTPUT	:=	$(CURDIR)/$(TARGET)
export TOPDIR	:=	$(CURDIR)

export VPATH	:=	$(foreach dir,$(SOURCES),$(CURDIR)/$(dir))

export DEPSDIR	:=	$(CURDIR)/$(BUILD)

CFILES		:=	$(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.c)))
SFILES		:=	$(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.s)))

export LD	:=	$(CC)

export OFILES	:=	$(CFILES:.c=.o) $(SFILES:.s=.o)

export INCLUDE	:=	$(foreach dir,$(INCLUDES),-I$(CURDIR)/$(dir)) \
			$(foreach dir,$(LIBDIRS),-I$(dir)/include) \
			-I$(CURDIR)/$(BUILD)

export LIBPATHS	:=	$(foreach dir,$(LIBDIRS),-L$(dir)/lib)

.PHONY: $(BUILD) clean all install

#---------------------------------------------------------------------------------
all: $(BUILD)

install: $(BUILD)
	@mkdir -p ../../../romfs/loader
	@cp exefs/main exefs/main.npdm ../../../romfs/loader/

$(BUILD):
	@[ -d $@ ] || mkdir -p $@
	@[ -d $(CURDIR)/exefs ] || mkdir -p $(CURDIR)/exefs
	@$(MAKE) --no-print-directory -C $(BUILD) -f $(CURDIR)/Makefile

#---------------------------------------------------------------------------------
clean:
	@echo clean ...
	@rm -fr $(BUILD) exefs $(TARGET).elf $(TARGET).map

#---------------------------------------------------------------------------------
else
.PHONY:	all

DEPENDS	:=	$(OFILES:.o=.d)

all	:	$(TOPDIR)/exefs/main $(TOPDIR)/exefs/main.npdm

$(TOPDIR)/exefs/main	:	$(OUTPUT).elf
	@echo built ... $(notdir $@)
	@elf2nso $(OUTPUT).elf $@

$(TOPDIR)/exefs/main.npdm	:	$(TOPDIR)/hbl.json
	@echo built ... $(notdir $@)
	@npdmtool $(TOPDIR)/hbl.json $@

$(OUTPUT).elf	:	$(OFILES)

-include $(DEPENDS)

#---------------------------------------------------------------------------------
endif
#---------------------------------------------------------------------------------
