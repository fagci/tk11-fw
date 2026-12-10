TARGET   = firmware

TOOLCHAIN = arm-none-eabi-
CC       = $(TOOLCHAIN)gcc
AS       = $(TOOLCHAIN)gcc
OBJCOPY  = $(TOOLCHAIN)objcopy
SIZE     = $(TOOLCHAIN)size

CPU      = -mcpu=cortex-m3 -mthumb

# -Os обязателен: бутлоадер 6.00.01 не запускает слишком большой образ.
# Проверено: -O2 со сканером дал 0x7770 — рация оставалась в update-режиме;
# -Os + LTO дают 0x68F8 (сканер, списки, ввод границ) и стартует.
# Держать firmware.bin < 0x7000.
CFLAGS   = $(CPU) -Os -flto -Wall -Wextra -std=c11
CFLAGS += -Werror=redundant-decls
CFLAGS  += -ffunction-sections -fdata-sections
CFLAGS  += -g -DPRINTF_DISABLE_SUPPORT_FLOAT -DPRINTF_DISABLE_SUPPORT_EXPONENTIAL -DPRINTF_DISABLE_SUPPORT_LONG_LONG -DPRINTF_DISABLE_SUPPORT_PTRDIFF_T

ASFLAGS  = $(CPU) -x assembler-with-cpp

LDFLAGS  = $(CPU) -flto -T linker.ld -nostartfiles
LDFLAGS += -Wl,--gc-sections
# INCLUDE abs_regs.ld ищется в cwd; -L. для надёжности
LDFLAGS += -L.
LDFLAGS += -Wl,-Map=$(TARGET).map
LDFLAGS += -Wl,--start-group -lc -lgcc -Wl,--end-group

SRC_DIR  = src

# irqs.h ищет core_cm3.h через ../../CMSIS/Include/ от src/inc/
# Итого CMSIS должен лежать в корне: CMSIS/Include/core_cm3.h
CMSIS_DIR = CMSIS/Include

# --- Sources ---
# Рекурсивно ищем .c во всём src/, включая driver/ и external/
C_SRCS  := $(shell find $(SRC_DIR) -name '*.c')
AS_SRCS := start.s

# --- Include пути ---
# Все директории, где лежат .h или .c (h рядом с c) + CMSIS
INC_DIRS := $(sort \
    $(dir $(C_SRCS)) \
    $(dir $(shell find $(SRC_DIR) -name '*.h')) \
)
CFLAGS  += $(addprefix -I,$(INC_DIRS))
CFLAGS  += -I$(CMSIS_DIR)

# --- Output directory ---
BUILD_DIR  = build

# --- Objects и dependency files ---
OBJS := $(C_SRCS:%.c=$(BUILD_DIR)/%.o) $(BUILD_DIR)/start.o
DEPS := $(C_SRCS:%.c=$(BUILD_DIR)/%.d)

# --- Готовые статические библиотеки в external/ ---
EXT_LIBS := $(wildcard $(SRC_DIR)/external/*.a)

# --- Правила ---
.PHONY: all clean size flash

all: $(TARGET).bin size

$(TARGET).elf: $(OBJS)
	$(CC) $(LDFLAGS) -o $@ $^ $(EXT_LIBS)

$(TARGET).bin: $(TARGET).elf
	$(OBJCOPY) -O binary $< $@

$(BUILD_DIR)/%.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -MMD -MP -c $< -o $@

$(BUILD_DIR)/start.o: start.s
	$(AS) $(ASFLAGS) -c $< -o $@

size: $(TARGET).elf
	$(SIZE) $<

# Прошивка через OpenOCD (настрой под свой адаптер)
flash: $(TARGET).bin
	openocd -f interface/cmsis-dap.cfg -f target/cortex_m.cfg \
	    -c "program $(TARGET).bin 0x00008000 verify reset exit"

-include $(DEPS)

clean:
	rm -rf $(BUILD_DIR)
	rm -f $(TARGET).elf $(TARGET).bin $(TARGET).map
