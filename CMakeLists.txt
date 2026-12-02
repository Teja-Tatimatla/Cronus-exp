cmake_minimum_required(VERSION 3.20)
project(cronus C ASM)

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(BOARD teensy41 CACHE STRING "board directory under app/boards")

execute_process(COMMAND git -C ${CMAKE_SOURCE_DIR}
  describe --always --dirty --tags
  OUTPUT_VARIABLE CRONUS_GIT OUTPUT_STRIP_TRAILING_WHITESPACE
  ERROR_QUIET
)

add_executable(cronus.elf
  arch/startup.c
  arch/vectors.c
  arch/dwt.c
  arch/context.S
  arch/port.c
  arch/fault.c
  arch/mpu.c
  arch/fpu.c
  arch/cache.c
  arch/critical.c
  kernel/sched.c
  kernel/task.c
  kernel/time.c
  kernel/wait.c
  kernel/idle.c
  kernel/notify.c
  kernel/report.c
  kernel/sem.c
  kernel/mutex.c
  kernel/queue.c
  kernel/timer.c
  kernel/device.c
  kernel/pm.c
  lib/cstrings.c
  bsp/boot.c
  bsp/clock.c
  bsp/lpm.c
  bsp/irq.c
  bsp/systimer.c
  drivers/uart.c
  drivers/gpio_imxrt.c
  drivers/pinctrl_imxrt.c
  drivers/dma_edma.c
  drivers/imu_icm20948.c
  drivers/spi_lpspi.c
  app/main.c
  app/fusion.c
  app/sleepsel/sleepsel_cmd.c
  app/sleepsel/sleepsel_tasks.c
  app/sleepsel/sleepsel_trace.c
  app/boards/${BOARD}/board_pins.c
  app/boards/${BOARD}/board_devices.c
)

target_include_directories(cronus.elf PRIVATE
  include
  arch
  bsp
  kernel
  drivers
  app/boards/${BOARD}
  app/sleepsel
)

target_compile_options(cronus.elf PRIVATE
  -mcpu=cortex-m7
  -mthumb
  -mfpu=fpv5-d16
  -mfloat-abi=hard
  -Wall -Wextra
  -Og -g
  -ffunction-sections -fdata-sections
  $<$<COMPILE_LANGUAGE:C>:-std=c11>
)

set_source_files_properties(app/fusion.c PROPERTIES
  COMPILE_OPTIONS "-Wdouble-promotion;-Wconversion"
)
target_link_libraries(cronus.elf PRIVATE m c gcc)

target_link_options(cronus.elf PRIVATE
  -mcpu=cortex-m7
  -mthumb
  -mfpu=fpv5-d16
  -mfloat-abi=hard
  -T${CMAKE_SOURCE_DIR}/linker/teensy41.ld
  -Wl,-Map=${CMAKE_BINARY_DIR}/cronus.map
  -Wl,--gc-sections
  -nostartfiles
  -nostdlib
)

target_compile_definitions(cronus.elf PRIVATE CRONUS_GIT="${CRONUS_GIT}")

add_custom_command(TARGET cronus.elf POST_BUILD
  COMMAND arm-none-eabi-objcopy -O ihex cronus.elf cronus.hex
  COMMAND arm-none-eabi-size cronus.elf
)
