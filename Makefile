TARGET   = FindMy
SRC_DIR  = src

CC  = $(TC32_HOME)/bin/tc32-elf-gcc
LD  = $(TC32_HOME)/bin/tc32-elf-ld
CP  = $(TC32_HOME)/bin/tc32-elf-objcopy

# Experimental: advertise in bursts and DEEPSLEEP_MODE in between, instead
# of advertising continuously with Suspend between events. See the comment
# block in src/app.c. Only worth it for cycle times well past the 10.24 s
# BLE adv-interval cap. Build with: make DEEPSLEEP_CYCLED_ADV=1
DEEPSLEEP_CYCLED_ADV ?= 0

CCFLAGS = -Wall -std=gnu99 \
          -DMCU_STARTUP_5316 -D__TL_LIB_5316__ -D__PROJECT_5316_BLE_SAMPLE__ \
          -DBLT_SOFTWARE_TIMER_ENABLE=1 \
          -DDEEPSLEEP_CYCLED_ADV=$(DEEPSLEEP_CYCLED_ADV) \
          -I $(SDK)/ -I $(SRC_DIR)/ \
          -ffunction-sections -fdata-sections

LDFLAGS = --gc-sections -T $(SDK)/boot.link
LIB     = $(SDK)/proj_lib/liblt_5316.a

BUILD_DIR = _build

DRIVERS_SRC = \
	$(SDK)/drivers/5316/gpio.c \
	$(SDK)/drivers/5316/analog.c \
	$(SDK)/drivers/5316/clock.c \
	$(SDK)/drivers/5316/bsp.c \
	$(SDK)/drivers/5316/flash.c \
	$(SDK)/drivers/5316/spi.c \
	$(SDK)/drivers/5316/timer.c \
	$(SDK)/drivers/5316/adc.c
DRIVERS_OBJS = $(addprefix $(BUILD_DIR)/drivers/, $(notdir $(DRIVERS_SRC:%.c=%.o)))

COMMON_SRC = \
	$(SDK)/common/string.c \
	$(SDK)/common/utility.c
COMMON_OBJS = $(addprefix $(BUILD_DIR)/common/, $(notdir $(COMMON_SRC:%.c=%.o)))

VENDORS_SRC = \
	$(SDK)/vendor/common/blt_common.c \
	$(SDK)/vendor/common/blt_soft_timer.c
VENDORS_OBJS = $(addprefix $(BUILD_DIR)/vendor/common/, $(notdir $(VENDORS_SRC:%.c=%.o)))

STARTUP_SRC = $(SDK)/boot/5316/cstartup_5316.S
STARTUP_OBJ = $(addprefix $(BUILD_DIR)/asm/, $(notdir $(STARTUP_SRC:%.S=%.o)))

DIVMOD_SRC = $(SDK)/div_mod.S
DIVMOD_OBJ = $(addprefix $(BUILD_DIR)/asm/, $(notdir $(DIVMOD_SRC:%.S=%.o)))

APP_SRC = $(SRC_DIR)/main.c $(SRC_DIR)/app.c
APP_OBJS = $(addprefix $(BUILD_DIR)/, $(notdir $(APP_SRC:%.c=%.o)))

all: $(BUILD_DIR)/$(TARGET).bin

$(BUILD_DIR)/$(TARGET).bin: $(BUILD_DIR)/$(TARGET)
	$(CP) -O binary $< $@

$(BUILD_DIR)/$(TARGET): $(APP_OBJS) $(DRIVERS_OBJS) $(COMMON_OBJS) $(VENDORS_OBJS) $(STARTUP_OBJ) $(DIVMOD_OBJ)
	$(LD) $(LDFLAGS) -o $@ $(APP_OBJS) $(DRIVERS_OBJS) $(COMMON_OBJS) $(VENDORS_OBJS) $(STARTUP_OBJ) $(DIVMOD_OBJ) $(LIB)

$(BUILD_DIR)/drivers/%.o: $(SDK)/drivers/5316/%.c
	mkdir -p $(BUILD_DIR)/drivers
	$(CC) -c $(CCFLAGS) -o $@ $<

$(BUILD_DIR)/common/%.o: $(SDK)/common/%.c
	mkdir -p $(BUILD_DIR)/common
	$(CC) -c $(CCFLAGS) -o $@ $<

$(BUILD_DIR)/vendor/common/%.o: $(SDK)/vendor/common/%.c
	mkdir -p $(BUILD_DIR)/vendor/common
	$(CC) -c $(CCFLAGS) -o $@ $<

$(BUILD_DIR)/asm/cstartup_5316.o: $(STARTUP_SRC)
	mkdir -p $(BUILD_DIR)/asm
	$(CC) -c $(CCFLAGS) $< -o $@

$(BUILD_DIR)/asm/div_mod.o: $(DIVMOD_SRC)
	mkdir -p $(BUILD_DIR)/asm
	$(CC) -c $(CCFLAGS) $< -o $@

$(BUILD_DIR)/%.o: $(SRC_DIR)/%.c
	mkdir -p $(BUILD_DIR)
	$(CC) -c $(CCFLAGS) -o $@ $<

.PHONY: clean
clean:
	rm -rf $(BUILD_DIR)
