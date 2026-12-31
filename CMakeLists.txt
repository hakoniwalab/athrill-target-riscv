cmake_minimum_required(VERSION 3.16)
project(athrill3 VERSION 0.3.0 LANGUAGES C CXX)

# The Athrill sources are C11 with GNU extensions. GCC 15 defaults to C23, where
# bool is a keyword and std_types.h's typedef no longer compiles.
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS ON)
include(GNUInstallDirs)
include(CTest)
find_package(Threads REQUIRED)

set(ATHRILL_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../athrill" CACHE PATH "Athrill core checkout")
get_filename_component(ATHRILL_SOURCE_DIR "${ATHRILL_SOURCE_DIR}" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
set(RISCV_XLEN 64 CACHE STRING "RISC-V register width")
set_property(CACHE RISCV_XLEN PROPERTY STRINGS 32 64)
if(NOT RISCV_XLEN STREQUAL "32" AND NOT RISCV_XLEN STREQUAL "64")
  message(FATAL_ERROR "RISCV_XLEN must be 32 or 64 (got: ${RISCV_XLEN})")
endif()
set(ATHRILL_ADDRESS_WIDTH ${RISCV_XLEN} CACHE STRING "Athrill bus address width" FORCE)
add_compile_definitions(CPU_CONFIG_XLEN=${RISCV_XLEN})
if(RISCV_XLEN STREQUAL "32")
  set(_riscv_erbium_default OFF)
else()
  set(_riscv_erbium_default ON)
endif()
option(RISCV_ERBIUM_COMPAT "Model AIFoundry Erbium behaviour (OFF: standard RV64)" ${_riscv_erbium_default})
option(RISCV_ESP32C3 "Model the ESP32-C3 CPU and internal memory" OFF)
if(RISCV_ESP32C3 AND NOT RISCV_XLEN STREQUAL "32")
  message(FATAL_ERROR "RISCV_ESP32C3 requires RV32")
endif()
if(RISCV_XLEN STREQUAL "32" AND RISCV_ERBIUM_COMPAT)
  message(FATAL_ERROR "RISCV_ERBIUM_COMPAT requires RV64")
endif()
# GDB remote debugging (athrill3 -g<port>): on when the core's GDB RSP server
# sends a target description and takes 64-bit addresses (toppers/athrill#85,
# #86) and the host has POSIX sockets.
set(_riscv_gdb_rsp_api "${ATHRILL_SOURCE_DIR}/src/debugger/rsp/gdb_rsp_target.h")
set(_riscv_gdb_rsp_default OFF)
if(EXISTS "${_riscv_gdb_rsp_api}" AND UNIX)
  file(STRINGS "${_riscv_gdb_rsp_api}" _riscv_gdb_rsp_xml REGEX "ATHRILL_GDB_RSP_TARGET_XML")
  if(_riscv_gdb_rsp_xml)
    set(_riscv_gdb_rsp_default ON)
  endif()
endif()
option(ATHRILL_ENABLE_GDB_RSP "Enable GDB remote debugging (athrill3 -g<port>)" ${_riscv_gdb_rsp_default})
if(ATHRILL_ENABLE_GDB_RSP AND NOT _riscv_gdb_rsp_xml)
  message(FATAL_ERROR "ATHRILL_ENABLE_GDB_RSP needs an Athrill core whose GDB RSP server sends a "
    "target description and takes 64-bit addresses (toppers/athrill#85, #86); update the core or set it OFF")
endif()
unset(_riscv_gdb_rsp_default)
unset(_riscv_gdb_rsp_api)
set(ATHRILL_TARGET_SUPPORTS_MULTI_INSTANCE ON)
# The other boards end the batch on every device read.
set(ATHRILL_TARGET_SUPPORTS_POLL_FAST_FORWARD ${RISCV_ESP32C3})
set(ATHRILL_TARGET_HAS_INITIAL_MPU_MAP ON)
if(ATHRILL_ENABLE_MULTI_INSTANCE)
  set(ATHRILL_TARGET_HAS_CONSOLE_INPUT ON)
  set(ATHRILL_TARGET_HAS_STATE ON)
  add_compile_definitions(ATHRILL_TARGET_HAS_STATE)
endif()
include("${ATHRILL_SOURCE_DIR}/cmake/AthrillCore.cmake")
set(ATHRILL_TARGET_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/src")
# The Devicetree runtime and the board models (hakoniwalab/athrill-device) next to this checkout.
set(ATHRILL_DEVICE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../athrill-device" CACHE PATH
    "hakoniwalab/athrill-device checkout with the Devicetree framework")
get_filename_component(ATHRILL_DEVICE_DIR "${ATHRILL_DEVICE_DIR}" ABSOLUTE
    BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
if(NOT EXISTS "${ATHRILL_DEVICE_DIR}/include/athrill_device_if.h")
  message(FATAL_ERROR "athrill-device is required: set ATHRILL_DEVICE_DIR (${ATHRILL_DEVICE_DIR})")
endif()
option(RISCV_DEVICE_TESTS "Also build and register athrill-device's own tests" ON)
set(_riscv_build_testing ${BUILD_TESTING})
if(NOT RISCV_DEVICE_TESTS)
  set(BUILD_TESTING OFF)
endif()
if(_riscv_build_testing AND RISCV_ESP32C3 AND ATHRILL_ENABLE_MULTI_INSTANCE AND NOT DEFINED ATHRILL_DEVICE_BUILD_BUS)
  set(ATHRILL_DEVICE_BUILD_BUS ON)	# esp32c3-bluetooth-bus
endif()
add_subdirectory("${ATHRILL_DEVICE_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/athrill-device")
set(BUILD_TESTING ${_riscv_build_testing})
unset(_riscv_build_testing)
option(ATHRILL_ENABLE_EXDEV "Enable external device loading" ON)
# Batched execution in the core's background loop: up to this many clocks
# without a device tick while no device event is due (see cpuemu.cpp).
add_compile_definitions(ATHRILL_TARGET_BATCH_CLOCKS=1024U)
if(RISCV_ERBIUM_COMPAT)
  add_compile_definitions(CPU_CONFIG_ERBIUM_COMPAT=1)
else()
  add_compile_definitions(CPU_CONFIG_ERBIUM_COMPAT=0)
endif()
add_compile_definitions(CPU_CONFIG_ESP32C3=$<BOOL:${RISCV_ESP32C3}>)

add_library(athrill_riscv_config INTERFACE)
target_compile_definitions(athrill_riscv_config INTERFACE
    CPUEMU_CLOCK_BUG_FIX SEARCH_REGION_OPTIMIZE DISABLE_BUS_ACCESS_LOG
    OPTIMIZE_USE_ONLY_1CPU MINIMUM_DEVICE_CONFIG DISABLE_DEVICE_VDEV DISABLE_CAN)
if(ATHRILL_ENABLE_EXDEV)
  target_compile_definitions(athrill_riscv_config INTERFACE EXDEV_ENABLE)
endif()
target_link_libraries(athrill_riscv_config INTERFACE Threads::Threads m ${CMAKE_DL_LIBS})
if(WIN32)
  target_link_libraries(athrill_riscv_config INTERFACE ws2_32)
endif()

set(RISCV_INCLUDES
    "${ATHRILL_DEVICE_DIR}/include"
    "${ATHRILL_SRC_DIR}" "${ATHRILL_SRC_DIR}/lib/dwarf" "${ATHRILL_SRC_DIR}/bus"
    "${ATHRILL_SRC_DIR}/cpu" "${ATHRILL_SRC_DIR}/device/mpu"
    "${ATHRILL_SRC_DIR}/debugger/interaction" "${ATHRILL_SRC_DIR}/debugger/interaction/inc"
    "${ATHRILL_SRC_DIR}/debugger/executor" "${ATHRILL_SRC_DIR}/main"
    "${ATHRILL_TARGET_SOURCE_DIR}/cpu" "${ATHRILL_TARGET_SOURCE_DIR}/cpu/config"
    "${ATHRILL_TARGET_SOURCE_DIR}/cpu/cpu_dec" "${ATHRILL_TARGET_SOURCE_DIR}/cpu/cpu_exec"
    "${ATHRILL_TARGET_SOURCE_DIR}/cpu/mpu" "${ATHRILL_TARGET_SOURCE_DIR}/cpu/jit"
    "${ATHRILL_TARGET_SOURCE_DIR}/device" "${ATHRILL_TARGET_SOURCE_DIR}/device/intc"
    "${ATHRILL_TARGET_SOURCE_DIR}/device/peripheral"
    "${ATHRILL_TARGET_SOURCE_DIR}/debugger/interaction/inc")
function(riscv_target name)
  athrill_apply_common_settings(${name})
  target_include_directories(${name} PRIVATE ${RISCV_INCLUDES})
  if(WIN32)	# pthread.h
    target_include_directories(${name} BEFORE PRIVATE "${ATHRILL_DEVICE_DIR}/compat/windows")
  endif()
  target_link_libraries(${name} PRIVATE athrill_riscv_config)
endfunction()

add_library(athrill_main STATIC ${ATHRILL_MAIN_SOURCES})
riscv_target(athrill_main)
target_link_libraries(athrill_main PUBLIC ${ATHRILL_HAKONIWA_LIBRARIES})

add_library(athrill_cui STATIC ${ATHRILL_CUI_SOURCES})
target_include_directories(athrill_cui PRIVATE "${ATHRILL_SRC_DIR}/debugger/executor/concrete_executor/target")
riscv_target(athrill_cui)

if(RISCV_XLEN STREQUAL "32")
  set(RISCV_ISA IMC)
  set(RISCV_TABLE_SUFFIX _rv32)
  set(RISCV_CSR_SOURCES src/cpu/cpu_exec/csr_rv32.c)
  if(RISCV_ESP32C3)
    list(APPEND RISCV_CSR_SOURCES src/cpu/cpu_exec/csr_esp32c3.c)
    set(RISCV_ESP32C3_MEMORY src/cpu/config/esp32c3_memory.c)
  endif()
else()
  set(RISCV_ISA IMFC)
  set(RISCV_TABLE_SUFFIX "")
  set(RISCV_FPU_SOURCES
    src/cpu/cpu_exec/op_exec_fpu.c
    src/cpu/cpu_exec/op_exec_fpu_arithmetic.c
    src/cpu/cpu_exec/op_exec_fpu_compare.c
    src/cpu/cpu_exec/op_exec_fpu_convert.c)
endif()

set(RISCV_CPU_SOURCES
  src/cpu/riscv_state.c
  src/cpu/config/cpu_config.c
  src/cpu/idle_spin_halt_riscv.c
  src/device/intc/intc_cpu.c
  src/cpu/cpu_dec/riscv_decode.c
  src/cpu/cpu_dec/riscv_instruction_table${RISCV_TABLE_SUFFIX}.c
  src/cpu/cpu_dec/riscv_compressed_table${RISCV_TABLE_SUFFIX}.c
  src/cpu/cpu_exec/op_exec.c
  src/cpu/cpu_exec/op_exec_arithm.c
  src/cpu/cpu_exec/op_exec_logic.c
  src/cpu/cpu_exec/op_exec_shift.c
  src/cpu/cpu_exec/op_exec_muldiv.c
  src/cpu/cpu_exec/op_exec_load.c
  src/cpu/cpu_exec/op_exec_store.c
  src/cpu/cpu_exec/op_exec_branch.c
  src/cpu/cpu_exec/op_exec_system.c
  ${RISCV_CSR_SOURCES}
  ${RISCV_FPU_SOURCES}
  src/cpu/mpu/pmp.c)
if(ATHRILL_ENABLE_JIT)
  list(APPEND RISCV_CPU_SOURCES src/cpu/jit/riscv_jit.c)
endif()

add_library(athrill_riscv_cpu STATIC
  ${RISCV_CPU_SOURCES}
  ${ATHRILL_JIT_SOURCES}
  "${ATHRILL_SRC_DIR}/lib/dbg_log.c")
riscv_target(athrill_riscv_cpu)

if(RISCV_ESP32C3)
  set(RISCV_ESP32C3_INTC src/device/intc/esp32c3_intc.c)
  set(RISCV_ESP32C3_BLUETOOTH src/device/esp32c3_bluetooth.c)
endif()
set(DEVICE_SOURCES ${ATHRILL_DEVICE_COMMON_SOURCES} ${ATHRILL_DEVICE_THREAD_SOURCES}
  ${RISCV_ESP32C3_MEMORY} ${RISCV_ESP32C3_INTC} ${RISCV_ESP32C3_BLUETOOTH}
  src/device/device.c
  src/device/intc/intc.c src/device/target_host.c src/device/device_tree.c
  src/debugger/executor/concrete_executor/dbg_target_cpu.c
  src/debugger/executor/concrete_executor/dbg_target_serial.c)
if(ATHRILL_ENABLE_EXDEV)
  list(APPEND DEVICE_SOURCES ${ATHRILL_DEVICE_EXDEV_SOURCES})
  if(NOT WIN32)
    list(APPEND DEVICE_SOURCES ${ATHRILL_DEVICE_EXDEV_POSIX_SOURCES})
  endif()
endif()
add_library(athrill_riscv_device STATIC ${DEVICE_SOURCES})
target_include_directories(athrill_riscv_device PRIVATE
  "${ATHRILL_SRC_DIR}/device/peripheral/target" "${ATHRILL_SRC_DIR}/device/peripheral/serial/fifo"
  "${ATHRILL_APL_DIR}/include")
riscv_target(athrill_riscv_device)
# GNU ld looks for a name only in later libraries: device.c saves the CPU, and the serial devices use athrill_std.
target_link_libraries(athrill_riscv_device PRIVATE athrill_riscv_cpu athrill_std athrill_device)

add_library(athrill_bus STATIC ${ATHRILL_BUS_SOURCES})
riscv_target(athrill_bus)
add_library(athrill_loader STATIC ${ATHRILL_LOADER_SOURCES})
riscv_target(athrill_loader)
add_library(athrill_mpu STATIC ${ATHRILL_MPU_SOURCES} src/cpu/config/mpu_config.c)
target_include_directories(athrill_mpu PRIVATE "${ATHRILL_SRC_DIR}/device/peripheral/serial/fifo" "${ATHRILL_SRC_DIR}/lib/dwarf/data_type")
riscv_target(athrill_mpu)
set(STD_SOURCES ${ATHRILL_STD_COMMON_SOURCES})
if(NOT WIN32)
  list(APPEND STD_SOURCES ${ATHRILL_STD_POSIX_SOURCES})
endif()
add_library(athrill_std STATIC ${STD_SOURCES})
riscv_target(athrill_std)

add_executable(athrill3 "${ATHRILL_MAIN_ENTRY_SOURCE}")
riscv_target(athrill3)
set(RISCV_EXECUTABLE_LIBRARIES athrill_main athrill_cui athrill_riscv_cpu
  athrill_riscv_device athrill_bus athrill_loader athrill_mpu athrill_std athrill_riscv_config)
# For every program with the whole simulator. The libraries need each other, and
# GNU ld looks for a name only in later ones: it has to go through them again.
function(riscv_link_simulator name)
  if(APPLE OR MSVC)
    target_link_libraries(${name} PRIVATE ${RISCV_EXECUTABLE_LIBRARIES})
  else()
    target_link_libraries(${name} PRIVATE -Wl,--start-group ${RISCV_EXECUTABLE_LIBRARIES} -Wl,--end-group)
  endif()
endfunction()
riscv_link_simulator(athrill3)
if(ATHRILL_BUILD_CPU_MODULE)
  athrill_add_cpu_module(athrill-cpu-riscv${RISCV_XLEN} ${RISCV_EXECUTABLE_LIBRARIES})
  riscv_target(athrill-cpu-riscv${RISCV_XLEN})
endif()
if(ATHRILL_HAKONIWA_RPATH)
 set_target_properties(athrill3 PROPERTIES BUILD_RPATH "${ATHRILL_HAKONIWA_RPATH}" INSTALL_RPATH "${ATHRILL_HAKONIWA_RPATH}")
endif()
install(TARGETS athrill3 RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")

if(BUILD_TESTING)
  add_test(NAME athrill3-usage COMMAND athrill3)
  if(ATHRILL_ENABLE_MULTI_INSTANCE)
    set(RISCV_MACHINE_STUB test/common/machine_stub.c)
  endif()
  add_executable(athrill-pmp-test test/pmp_test.c src/cpu/mpu/pmp.c src/cpu/cpu_exec/op_exec.c ${RISCV_CSR_SOURCES})
  target_include_directories(athrill-pmp-test PRIVATE src/cpu src/cpu/config src/cpu/mpu)
  riscv_target(athrill-pmp-test)
  add_test(NAME athrill-pmp COMMAND athrill-pmp-test)
  if(RISCV_ESP32C3)
    add_executable(athrill-esp32c3-cpu-test test/esp32c3_cpu_test.c
      ${RISCV_ESP32C3_MEMORY}
      test/common/host_cpuemu_stub.c test/common/idle_spin_halt_stub.c ${RISCV_MACHINE_STUB})
    riscv_target(athrill-esp32c3-cpu-test)
    target_link_libraries(athrill-esp32c3-cpu-test PRIVATE athrill_riscv_cpu athrill_mpu athrill_std)
    add_test(NAME athrill-esp32c3-cpu COMMAND athrill-esp32c3-cpu-test)
  elseif(RISCV_XLEN STREQUAL "32")
    add_executable(athrill-csr32-test test/csr32_test.c
      test/common/host_cpuemu_stub.c test/common/idle_spin_halt_stub.c ${RISCV_MACHINE_STUB}
      src/debugger/executor/concrete_executor/dbg_target_cpu.c)
    riscv_target(athrill-csr32-test)
    target_link_libraries(athrill-csr32-test PRIVATE athrill_riscv_cpu)
    add_test(NAME athrill-csr32 COMMAND athrill-csr32-test)
  endif()
  if(RISCV_XLEN STREQUAL "64")
  add_executable(athrill-clock-counter-test test/clock_counter_test.c
    ${RISCV_CPU_SOURCES}
    ${ATHRILL_JIT_SOURCES}
    "${ATHRILL_SRC_DIR}/main/athrill_idle_spin_halt.c"
    src/device/device.c src/device/intc/intc.c ${RISCV_MACHINE_STUB})
  riscv_target(athrill-clock-counter-test)
  add_test(NAME athrill-clock-counter COMMAND athrill-clock-counter-test)
  set(_fpu_fast_test_sources test/fpu_fast_test.c
    ${RISCV_CPU_SOURCES}
    ${ATHRILL_JIT_SOURCES}
    "${ATHRILL_SRC_DIR}/main/athrill_idle_spin_halt.c"
    src/device/device.c src/device/intc/intc.c ${RISCV_MACHINE_STUB})
  add_executable(athrill-fpu-fast-test ${_fpu_fast_test_sources})
  riscv_target(athrill-fpu-fast-test)
  target_compile_definitions(athrill-fpu-fast-test PRIVATE ATHRILL_FPU_FAST_TEST=1)
  if(RISCV_ERBIUM_COMPAT)
    target_compile_options(athrill-fpu-fast-test PRIVATE
      -UCPU_CONFIG_ERBIUM_COMPAT -DCPU_CONFIG_ERBIUM_COMPAT=0)
  endif()
  add_test(NAME athrill-fpu-fast COMMAND athrill-fpu-fast-test)
  if(RISCV_ERBIUM_COMPAT)
    add_executable(athrill-fpu-fast-erbium-test ${_fpu_fast_test_sources})
    riscv_target(athrill-fpu-fast-erbium-test)
    target_compile_definitions(athrill-fpu-fast-erbium-test PRIVATE ATHRILL_FPU_FAST_TEST=1)
    add_test(NAME athrill-fpu-fast-erbium COMMAND athrill-fpu-fast-erbium-test)
  endif()
  unset(_fpu_fast_test_sources)
  endif()
  if(ATHRILL_ENABLE_JIT)
    add_executable(athrill-jit-diff-test test/jit_diff_test.c
      ${RISCV_CPU_SOURCES} ${ATHRILL_JIT_SOURCES}
      "${ATHRILL_SRC_DIR}/main/athrill_idle_spin_halt.c"
      src/device/device.c src/device/intc/intc.c ${RISCV_ESP32C3_INTC} ${RISCV_ESP32C3_MEMORY} ${RISCV_MACHINE_STUB})
    riscv_target(athrill-jit-diff-test)
    target_compile_definitions(athrill-jit-diff-test PRIVATE ATHRILL_JIT_DIFF_TEST=1)
    if(RISCV_ESP32C3)
      target_sources(athrill-jit-diff-test PRIVATE "${ATHRILL_DEVICE_DIR}/src/esp32c3_intmtx.c")
    endif()
    add_test(NAME athrill-jit-diff COMMAND athrill-jit-diff-test)
  endif()
  add_executable(athrill-symbol-lookup-test "${ATHRILL_SOURCE_DIR}/test/symbol_lookup_test.c"
    "${ATHRILL_SRC_DIR}/lib/symbol_ops.c")
  riscv_target(athrill-symbol-lookup-test)
  add_test(NAME athrill-symbol-lookup COMMAND athrill-symbol-lookup-test)
  add_executable(athrill-mmio-register-test test/mmio_register_test.c ${RISCV_MACHINE_STUB})
  riscv_target(athrill-mmio-register-test)
  add_test(NAME athrill-mmio-register COMMAND athrill-mmio-register-test)
  # Decoder dump for test/crosscheck_decoder.py.
  add_executable(athrill-decoder-dump test/decoder_dump.c)
  riscv_target(athrill-decoder-dump)
  riscv_link_simulator(athrill-decoder-dump)
  add_executable(athrill-decode-benchmark test/decode_benchmark.c
    ${RISCV_CPU_SOURCES} ${ATHRILL_JIT_SOURCES} test/common/host_cpuemu_stub.c test/common/idle_spin_halt_stub.c ${RISCV_MACHINE_STUB})
  riscv_target(athrill-decode-benchmark)
  add_executable(athrill-decode-test test/decode_test.c)
  riscv_target(athrill-decode-test)
  riscv_link_simulator(athrill-decode-test)
  add_test(NAME athrill-decode COMMAND athrill-decode-test)

  # Firmware tests: build the programs with test/build-firmware.sh into
  # RISCV_FIRMWARE_DIR (Docker cross toolchain), then re-run CMake.
  set(RISCV_FIRMWARE_DIR "${CMAKE_BINARY_DIR}/firmware" CACHE PATH
    "Directory with the bare-metal test programs built by test/build-firmware.sh")
  set(NUTTX_ELF "" CACHE FILEPATH "NuttX minion:nsh ELF for the NuttX boot test (optional)")
  # RISCV_FIRMWARE_TESTS=ON (acceptance builds): build the firmware with the
  # Docker toolchain as part of the build, rebuild it when its sources
  # change, register every firmware test and the objdump decoder cross-check,
  # and fail at configure time when Docker or Python is missing instead of
  # silently registering fewer tests.
  option(RISCV_FIRMWARE_TESTS "Build the firmware and require all firmware tests" OFF)
  find_package(Python3 COMPONENTS Interpreter)
  if(Python3_FOUND)
    add_test(NAME compare-sail-trace-parser COMMAND Python3::Interpreter
      "${CMAKE_CURRENT_SOURCE_DIR}/test/compare_sail_trace_test.py")
  endif()
  set(LLVM_OBJDUMP_PATH "" CACHE PATH "Directory containing llvm-objdump and llvm-objcopy")
  if(LLVM_OBJDUMP_PATH AND Python3_FOUND)
    unset(_llvm_objdump CACHE)
    find_program(_llvm_objdump llvm-objdump PATHS "${LLVM_OBJDUMP_PATH}" NO_DEFAULT_PATH)
    if(_llvm_objdump)
      add_test(NAME decoder-crosscheck-llvm COMMAND Python3::Interpreter
        "${CMAKE_CURRENT_SOURCE_DIR}/test/crosscheck_decoder.py"
        --xlen ${RISCV_XLEN} --llvm-objdump "${_llvm_objdump}"
        --dump $<TARGET_FILE:athrill-decoder-dump>)
    endif()
  endif()
  if(RISCV_FIRMWARE_TESTS AND RISCV_XLEN STREQUAL "32")
    message(FATAL_ERROR "RISCV_FIRMWARE_TESTS requires RV64")
  endif()
  if(RISCV_FIRMWARE_TESTS AND RISCV_XLEN STREQUAL "64")
    find_program(DOCKER_EXECUTABLE docker)
    if(NOT DOCKER_EXECUTABLE OR NOT Python3_FOUND)
      message(FATAL_ERROR "RISCV_FIRMWARE_TESTS needs Docker (image "
        "athrill-riscv-toolchain:ubuntu24, see tools/docker) and Python 3")
    endif()
    file(GLOB_RECURSE _firmware_sources CONFIGURE_DEPENDS
      "${CMAKE_CURRENT_SOURCE_DIR}/test/*.S" "${CMAKE_CURRENT_SOURCE_DIR}/test/*.ld"
      "${CMAKE_CURRENT_SOURCE_DIR}/test/rv64i/*.c" "${CMAKE_CURRENT_SOURCE_DIR}/test/rv64f/*.c"
      "${CMAKE_CURRENT_SOURCE_DIR}/test/erbium/*.c" "${CMAKE_CURRENT_SOURCE_DIR}/test/pmp/*.c"
      "${CMAKE_CURRENT_SOURCE_DIR}/test/csr/*.c" "${CMAKE_CURRENT_SOURCE_DIR}/test/fetch/*.c"
      "${CMAKE_CURRENT_SOURCE_DIR}/test/mpu/*.c" "${CMAKE_CURRENT_SOURCE_DIR}/test/common/*.h")
    add_custom_command(OUTPUT "${RISCV_FIRMWARE_DIR}/firmware.stamp"
      COMMAND "${CMAKE_CURRENT_SOURCE_DIR}/test/build-firmware.sh" "${RISCV_FIRMWARE_DIR}"
      COMMAND "${CMAKE_COMMAND}" -E touch "${RISCV_FIRMWARE_DIR}/firmware.stamp"
      DEPENDS ${_firmware_sources} "${CMAKE_CURRENT_SOURCE_DIR}/test/build-firmware.sh"
      COMMENT "Building the bare-metal test firmware (Docker)")
    add_custom_target(riscv-firmware ALL DEPENDS "${RISCV_FIRMWARE_DIR}/firmware.stamp")
    add_test(NAME decoder-crosscheck-objdump COMMAND Python3::Interpreter
      "${CMAKE_CURRENT_SOURCE_DIR}/test/crosscheck_decoder.py"
      --dump $<TARGET_FILE:athrill-decoder-dump>)
  endif()
  # The program NAME: the one built here, else the one that comes with the sources.
  function(riscv_test_program variable name)
    set(file "${RISCV_FIRMWARE_DIR}/${name}")
    if(NOT RISCV_FIRMWARE_TESTS AND NOT EXISTS "${file}")
      set(file "${CMAKE_CURRENT_SOURCE_DIR}/test/prebuilt/${name}")
    endif()
    set(${variable} "${file}" PARENT_SCOPE)
  endfunction()
  set(_runner "${CMAKE_CURRENT_SOURCE_DIR}/test/run_firmware_test.py")
  set(_erbium "${CMAKE_CURRENT_SOURCE_DIR}/test/erbium")
  # The board from athrill-device's Erbium Devicetree (absolute path for CTest).
  file(READ "${_erbium}/device_config.txt" _erbium_base_config)
  set(_erbium_config "${CMAKE_BINARY_DIR}/erbium-device-config.txt")
  file(WRITE "${_erbium_config}"
    "${_erbium_base_config}DEVICE_CONFIG_DEVICE_TREE ${ATHRILL_DEVICE_DIR}/boards/erbium/erbium.dtb\n")
  # Text on the UART and interrupts of an ESP32-C3.
  if(RISCV_ESP32C3 AND Python3_FOUND)
    file(WRITE "${CMAKE_BINARY_DIR}/esp32c3-device-config.txt"
      "DEVICE_CONFIG_DEVICE_TREE ${ATHRILL_DEVICE_DIR}/boards/esp32c3/esp32c3.dtb\nDEVICE_CPU_FREQ 160\n")
    set(bluetooth_modes)
    if(ATHRILL_ENABLE_JIT)
      list(APPEND bluetooth_modes jit)
    endif()
    if(ATHRILL_ENABLE_POLL_FAST_FORWARD)
      list(APPEND bluetooth_modes poll)
    endif()
    if(ATHRILL_ENABLE_MULTI_INSTANCE)
      list(APPEND bluetooth_modes snapshot)
      if(TARGET athrill_device_bus)
        add_test(NAME esp32c3-bluetooth-bus COMMAND Python3::Interpreter -B
          "${CMAKE_CURRENT_SOURCE_DIR}/test/esp32c3/bluetooth_bus.py"
          $<TARGET_FILE:athrill3> $<TARGET_FILE:athrill_device_bus> ${bluetooth_modes})
        set_tests_properties(esp32c3-bluetooth-bus PROPERTIES TIMEOUT 120)
      else()
        message(WARNING "esp32c3-bluetooth-bus is NOT registered: configure with -DATHRILL_DEVICE_BUILD_BUS=ON")
      endif()
    endif()
    add_test(NAME esp32c3-bluetooth COMMAND Python3::Interpreter -B
      "${CMAKE_CURRENT_SOURCE_DIR}/test/esp32c3/bluetooth.py" $<TARGET_FILE:athrill3>
      "${ATHRILL_DEVICE_DIR}/boards/esp32c3/esp32c3.dtb" ${bluetooth_modes})
    set_tests_properties(esp32c3-bluetooth PROPERTIES TIMEOUT 300)
    # A test of a Python script, and once more with the JIT
    function(esp32c3_script name timeout)
      add_test(NAME ${name} COMMAND Python3::Interpreter -B ${ARGN})
      set_tests_properties(${name} PROPERTIES TIMEOUT ${timeout})
      if(ATHRILL_ENABLE_JIT)
        add_test(NAME ${name}-jit COMMAND Python3::Interpreter -B ${ARGN} --jit)
        set_tests_properties(${name}-jit PROPERTIES TIMEOUT ${timeout})
      endif()
    endfunction()
    function(esp32c3_firmware name config elf clocks)
      set(args --athrill $<TARGET_FILE:athrill3>
        --memory "${CMAKE_CURRENT_SOURCE_DIR}/test/esp32c3/memory.txt"
        --device-config "${CMAKE_BINARY_DIR}/${config}" --elf "${elf}"
        --clocks ${clocks} ${ARGN})
      add_test(NAME firmware-esp32c3-${name} COMMAND Python3::Interpreter "${_runner}" ${args})
      if(ATHRILL_ENABLE_JIT)
        add_test(NAME firmware-esp32c3-${name}-jit COMMAND Python3::Interpreter "${_runner}" ${args} --compare-jit)
        set_tests_properties(firmware-esp32c3-${name}-jit PROPERTIES TIMEOUT 300)
      endif()
    endfunction()
    foreach(_program uart interrupt)
      riscv_test_program(_program_elf esp32c3-${_program}-test.elf)
      esp32c3_firmware(${_program} esp32c3-device-config.txt "${_program_elf}" 6000000)
    endforeach()
    riscv_test_program(_batch_elf esp32c3-batch-test.elf)
    riscv_test_program(_reset_elf esp32c3-reset-test.elf)
    riscv_test_program(_clock_elf esp32c3-clock-test.elf)
    foreach(program reset clock)
      esp32c3_script(esp32c3-${program} 300
        "${CMAKE_CURRENT_SOURCE_DIR}/test/esp32c3/reset.py" $<TARGET_FILE:athrill3>
        "${CMAKE_CURRENT_SOURCE_DIR}/test/esp32c3/memory.txt"
        "${CMAKE_BINARY_DIR}/esp32c3-device-config.txt" "${_${program}_elf}" ${program})
    endforeach()
    # Count ticks and supply console input only in the test executable.
    add_executable(athrill-esp32c3-batch-test "${ATHRILL_MAIN_ENTRY_SOURCE}"
      src/device/device_tree.c test/esp32c3/batch_host.c)
    riscv_target(athrill-esp32c3-batch-test)
    target_compile_definitions(athrill-esp32c3-batch-test PRIVATE athrill_device_tick=batch_tick)
    riscv_link_simulator(athrill-esp32c3-batch-test)
    set(batch_plugin)
    if(EXISTS "${ATHRILL_DEVICE_DIR}/tests/test_plugin.c")
      if(NOT TARGET test_plugin_good)
        add_library(test_plugin_good MODULE "${ATHRILL_DEVICE_DIR}/tests/test_plugin.c")
        target_compile_definitions(test_plugin_good PRIVATE ATHRILL_DEVICE_STANDALONE_TYPES)
        target_include_directories(test_plugin_good PRIVATE "${ATHRILL_DEVICE_DIR}/include")
      endif()
      add_dependencies(athrill-esp32c3-batch-test test_plugin_good)
      set(batch_plugin $<TARGET_FILE:test_plugin_good>)
    endif()
    add_test(NAME esp32c3-batch COMMAND Python3::Interpreter
      "${CMAKE_CURRENT_SOURCE_DIR}/test/esp32c3/batch.py"
      $<TARGET_FILE:athrill-esp32c3-batch-test>
      "${CMAKE_CURRENT_SOURCE_DIR}/test/esp32c3/memory.txt"
      "${CMAKE_BINARY_DIR}/esp32c3-device-config.txt"
      "${_batch_elf}" ${batch_plugin})
    if(ATHRILL_ENABLE_JIT)
      add_test(NAME esp32c3-batch-jit COMMAND Python3::Interpreter
        "${CMAKE_CURRENT_SOURCE_DIR}/test/esp32c3/batch.py" --jit
        $<TARGET_FILE:athrill-esp32c3-batch-test>
        "${CMAKE_CURRENT_SOURCE_DIR}/test/esp32c3/memory.txt"
        "${CMAKE_BINARY_DIR}/esp32c3-device-config.txt"
        "${_batch_elf}" ${batch_plugin})
    endif()
    if(ATHRILL_ENABLE_POLL_FAST_FORWARD)
      riscv_test_program(_poll_elf esp32c3-poll-test.elf)
      # Count ticks and supply console input only in the test executable.
      add_executable(athrill-esp32c3-poll-test "${ATHRILL_MAIN_ENTRY_SOURCE}"
        src/device/device_tree.c test/esp32c3/poll_host.c)
      riscv_target(athrill-esp32c3-poll-test)
      target_compile_definitions(athrill-esp32c3-poll-test PRIVATE athrill_device_tick=poll_tick)
      riscv_link_simulator(athrill-esp32c3-poll-test)
      set(poll_snapshot)
      if(ATHRILL_ENABLE_MULTI_INSTANCE)
        set(poll_snapshot snapshot)
      endif()
      foreach(mhz 20 80 160)
        esp32c3_script(esp32c3-poll-${mhz}mhz 600
          "${CMAKE_CURRENT_SOURCE_DIR}/test/esp32c3/poll.py" $<TARGET_FILE:athrill-esp32c3-poll-test>
          "${CMAKE_CURRENT_SOURCE_DIR}/test/esp32c3/memory.txt" "${CMAKE_BINARY_DIR}/esp32c3-device-config.txt"
          "${_poll_elf}" ${mhz} ${poll_snapshot})
      endforeach()
    endif()
    # The chip's own ROM and an official image of AtomVM, which the user gets: README.md.
    if(EXISTS "${RISCV_FIRMWARE_DIR}/esp32c3-rom.elf" AND EXISTS "${RISCV_FIRMWARE_DIR}/esp32c3-atomvm-flash.bin")
      file(WRITE "${CMAKE_BINARY_DIR}/esp32c3-atomvm-config.txt"
        "DEVICE_CONFIG_DEVICE_TREE ${ATHRILL_DEVICE_DIR}/boards/esp32c3/esp32c3.dtb\nDEVICE_CPU_FREQ 160\n"
        "DEBUG_FUNC_ENABLE_SKIP_CLOCK 1\nDEVICE_CONFIG_FLASH_main ${RISCV_FIRMWARE_DIR}/esp32c3-atomvm-flash.bin\n")
      esp32c3_firmware(atomvm esp32c3-atomvm-config.txt "${RISCV_FIRMWARE_DIR}/esp32c3-rom.elf" 200000000
        --expect "AtomVM finished with return value: ok")
      esp32c3_script(firmware-esp32c3-wifi 900
        "${CMAKE_CURRENT_SOURCE_DIR}/test/esp32c3/wifi.py" $<TARGET_FILE:athrill3>
        "${CMAKE_CURRENT_SOURCE_DIR}/test/esp32c3/memory.txt" "${ATHRILL_DEVICE_DIR}/boards/esp32c3/esp32c3-wifi.dtb"
        "${RISCV_FIRMWARE_DIR}/esp32c3-atomvm-flash.bin" "${RISCV_FIRMWARE_DIR}/esp32c3-rom.elf" run)
      # Programs for GPIO, PWM, I2C, ADC and SPI on the same AtomVM. pin_log prints when a pin changes.
      add_library(esp32c3_pin_log MODULE test/esp32c3/io/pin_log.c)
      target_compile_definitions(esp32c3_pin_log PRIVATE ATHRILL_DEVICE_STANDALONE_TYPES)
      target_include_directories(esp32c3_pin_log PRIVATE "${ATHRILL_DEVICE_DIR}/include")
      set(_skips 0)
      if(ATHRILL_DEVICE_ENABLE_TICK_SKIP)
        list(APPEND _skips 1)
      endif()
      foreach(program gpio_blink pwm_fade i2c_talk adc_read spi_talk)
        foreach(skip IN LISTS _skips)
          esp32c3_script(esp32c3-atomvm-${program}-skip-${skip} 300
            "${CMAKE_CURRENT_SOURCE_DIR}/test/esp32c3/io/atomvm.py" $<TARGET_FILE:athrill3>
            "${CMAKE_CURRENT_SOURCE_DIR}/test/esp32c3/memory.txt"
            "${CMAKE_CURRENT_SOURCE_DIR}/test/prebuilt/esp32c3-io-log.dtb" $<TARGET_FILE:esp32c3_pin_log>
            "${RISCV_FIRMWARE_DIR}/esp32c3-atomvm-flash.bin" "${RISCV_FIRMWARE_DIR}/esp32c3-rom.elf"
            "${CMAKE_CURRENT_SOURCE_DIR}/test/prebuilt/${program}.avm" ${skip})
        endforeach()
      endforeach()
    endif()
  endif()
  if(ATHRILL_ENABLE_MULTI_INSTANCE AND Python3_FOUND)
    set(state_variant rv${RISCV_XLEN})
    if(RISCV_ESP32C3)
      set(state_variant esp32c3)
    endif()
    set(state_spec "${CMAKE_CURRENT_BINARY_DIR}/state-spec")
    file(MAKE_DIRECTORY "${state_spec}")
    foreach(spec state-not-saved.txt state-versions.txt)
      set(source "${CMAKE_CURRENT_SOURCE_DIR}/docs/${spec}")
      set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${source}")
      file(STRINGS "${source}" lines)
      file(WRITE "${state_spec}/${spec}" "")
      foreach(line IN LISTS lines)
        if(line MATCHES "# only .* jit$" AND NOT ATHRILL_ENABLE_JIT)
          continue()
        endif()
        if(NOT line MATCHES "# only " OR line MATCHES "# only (.* )?${state_variant}( |$)")
          file(APPEND "${state_spec}/${spec}" "${line}\n")
        endif()
      endforeach()
    endforeach()
    get_target_property(state_includes athrill_riscv_device INCLUDE_DIRECTORIES)
    get_target_property(state_defines athrill_riscv_config INTERFACE_COMPILE_DEFINITIONS)
    if(ATHRILL_ENABLE_JIT)
      list(APPEND state_defines ATHRILL_ENABLE_JIT)
    endif()
    list(APPEND state_defines ATHRILL_TARGET_HAS_STATE ATHRILL_ENABLE_MULTI_INSTANCE
      ATHRILL_TARGET_SUPPORTS_MULTI_INSTANCE ATHRILL_ENABLE_POLL_FAST_FORWARD ATHRILL_ADDRESS_WIDTH=${RISCV_XLEN}
      CPU_CONFIG_XLEN=${RISCV_XLEN} CPU_CONFIG_ESP32C3=${RISCV_ESP32C3}
      CPU_CONFIG_ERBIUM_COMPAT=${RISCV_ERBIUM_COMPAT})
    list(TRANSFORM state_defines REPLACE "=ON$" "=1")
    list(TRANSFORM state_defines REPLACE "=OFF$" "=0")
    list(TRANSFORM state_includes PREPEND "-I")
    list(TRANSFORM state_defines PREPEND "-D")
    set(state_tool "${ATHRILL_DEVICE_DIR}/tools/state_fields.py")
    set(state_args --spec "${state_spec}" ${state_includes} ${state_defines}
      --root riscv_state.c riscv_core_state TargetCoreType,CpuRegisterType,RiscvCsrType
      --root device.c target_cpu_state TargetCpuStateType,RiscvDeviceState)
    if(RISCV_ESP32C3)
      list(APPEND state_args --root esp32c3_intmtx.c athrill_esp32c3_intmtx_fields AthrillEsp32c3Intmtx)
    endif()
    list(APPEND state_args "${ATHRILL_TARGET_SOURCE_DIR}/cpu/riscv_state.c" "${ATHRILL_TARGET_SOURCE_DIR}/device/device.c")
    if(RISCV_ESP32C3)
      list(APPEND state_args "${ATHRILL_DEVICE_DIR}/src/esp32c3_intmtx.c")
    endif()
    # They read the sources with clang; the result is the same on every system.
    if(NOT WIN32)
      add_test(NAME state-fields COMMAND Python3::Interpreter -B "${state_tool}" ${state_args})
      add_test(NAME state-fields-mutations COMMAND Python3::Interpreter -B
        "${CMAKE_CURRENT_SOURCE_DIR}/test/snapshot/test_state_fields.py" "${state_tool}" ${state_args})
      set_tests_properties(state-fields state-fields-mutations PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 60)
    endif()
    if(RISCV_ESP32C3)
      riscv_test_program(_snapshot_elf esp32c3-snapshot.elf)
      add_test(NAME snapshot-esp32c3-clock COMMAND Python3::Interpreter -B
        "${CMAKE_CURRENT_SOURCE_DIR}/test/snapshot/clock.py" $<TARGET_FILE:athrill3>
        "${CMAKE_CURRENT_SOURCE_DIR}/test/esp32c3/memory.txt"
        "${CMAKE_BINARY_DIR}/esp32c3-device-config.txt" "${_clock_elf}")
      set_tests_properties(snapshot-esp32c3-clock PROPERTIES TIMEOUT 300)
      add_test(NAME snapshot-esp32c3-reset COMMAND Python3::Interpreter -B
        "${CMAKE_CURRENT_SOURCE_DIR}/test/snapshot/reset.py" $<TARGET_FILE:athrill3>
        "${CMAKE_CURRENT_SOURCE_DIR}/test/esp32c3/memory.txt"
        "${CMAKE_BINARY_DIR}/esp32c3-device-config.txt" "${_reset_elf}")
      set_tests_properties(snapshot-esp32c3-reset PROPERTIES TIMEOUT 300)
      add_executable(athrill-esp32c3-reset-test test/esp32c3/reset_host.cpp src/device/device_tree.c)
      riscv_target(athrill-esp32c3-reset-test)
      target_compile_definitions(athrill-esp32c3-reset-test PRIVATE athrill_device_tick=reset_tick)
      riscv_link_simulator(athrill-esp32c3-reset-test)
      add_test(NAME esp32c3-reset-host COMMAND athrill-esp32c3-reset-test
        "${CMAKE_CURRENT_SOURCE_DIR}/test/esp32c3/memory.txt"
        "${CMAKE_BINARY_DIR}/esp32c3-device-config.txt" "${_reset_elf}")
      # What is typed reaches UART0 and comes back. A line longer than the UART's memory, all at once, too.
      riscv_test_program(_echo_elf esp32c3-echo-test.elf)
      string(REPEAT "0123456789" 30 _line)
      foreach(skip 0 1)
        set(_echo "${CMAKE_BINARY_DIR}/esp32c3-echo-skip-${skip}")
        file(READ "${CMAKE_BINARY_DIR}/esp32c3-device-config.txt" _echo_config)
        file(WRITE "${_echo}.txt" "${_echo_config}DEBUG_FUNC_ENABLE_SKIP_CLOCK ${skip}\n"
          "DEVICE_CONFIG_DEVICE_TICK_SKIP ${skip}\n")
        file(WRITE "${_echo}.test"
          "machine c3 -c1 -m \"${CMAKE_CURRENT_SOURCE_DIR}/test/esp32c3/memory.txt\" -d \"${_echo}.txt\" \"${_echo_elf}\"\n"
          "limit 2s\nwait \"echo ready\\n\"\nsend \"hello\\n\"\nwait \"HELLO 005\\n\"\n"
          "send \"${_line}\\nend\\n\"\nwait \"${_line} 300\\nEND 003\\n\"\n")
        add_test(NAME esp32c3-echo-skip-${skip} COMMAND athrill3 --test "${_echo}.test")
        set_tests_properties(esp32c3-echo-skip-${skip} PROPERTIES TIMEOUT 60)
      endforeach()
      riscv_test_program(_snapshot_dtb esp32c3-snapshot.dtb)
      foreach(skip 0 1)
        add_test(NAME snapshot-esp32c3-skip-${skip} COMMAND Python3::Interpreter -B
          "${CMAKE_CURRENT_SOURCE_DIR}/test/snapshot/run.py" $<TARGET_FILE:athrill3>
          "${_snapshot_elf}" "${_snapshot_dtb}" ${skip})
        set_tests_properties(snapshot-esp32c3-skip-${skip} PROPERTIES RUN_SERIAL TRUE TIMEOUT 300)
        if(ATHRILL_ENABLE_JIT)
          add_test(NAME snapshot-esp32c3-jit-skip-${skip} COMMAND Python3::Interpreter -B
            "${CMAKE_CURRENT_SOURCE_DIR}/test/snapshot/run.py" $<TARGET_FILE:athrill3>
            "${_snapshot_elf}" "${_snapshot_dtb}" ${skip} --jit)
          set_tests_properties(snapshot-esp32c3-jit-skip-${skip} PROPERTIES RUN_SERIAL TRUE TIMEOUT 300)
        endif()
      endforeach()
      # Two machines whose GPIO, LEDC, I2C, SPI, DMA and ADC are all busy at the saves
      riscv_test_program(_io_elf esp32c3-io-test.elf)
      riscv_test_program(_io_dtb esp32c3-io.dtb)
      foreach(skip 0 1)
        esp32c3_script(snapshot-esp32c3-io-skip-${skip} 300
          "${CMAKE_CURRENT_SOURCE_DIR}/test/snapshot/io.py" $<TARGET_FILE:athrill3>
          "${CMAKE_CURRENT_SOURCE_DIR}/test/esp32c3/memory.txt" "${_io_dtb}" "${_io_elf}" ${skip})
      endforeach()
    endif()
    # The files of firmware-esp32c3-atomvm
    if(RISCV_ESP32C3 AND EXISTS "${RISCV_FIRMWARE_DIR}/esp32c3-rom.elf" AND EXISTS "${RISCV_FIRMWARE_DIR}/esp32c3-atomvm-flash.bin")
      foreach(skip 0 1)
        add_test(NAME snapshot-esp32c3-atomvm-skip-${skip} COMMAND Python3::Interpreter -B
          "${CMAKE_CURRENT_SOURCE_DIR}/test/snapshot/atomvm.py" $<TARGET_FILE:athrill3>
          "${CMAKE_CURRENT_SOURCE_DIR}/test/esp32c3/memory.txt" "${ATHRILL_DEVICE_DIR}/boards/esp32c3/esp32c3.dtb"
          "${RISCV_FIRMWARE_DIR}/esp32c3-atomvm-flash.bin" "${RISCV_FIRMWARE_DIR}/esp32c3-rom.elf" ${skip})
        set_tests_properties(snapshot-esp32c3-atomvm-skip-${skip} PROPERTIES TIMEOUT 300)
        if(ATHRILL_ENABLE_JIT)
          add_test(NAME snapshot-esp32c3-atomvm-jit-skip-${skip} COMMAND Python3::Interpreter -B
            "${CMAKE_CURRENT_SOURCE_DIR}/test/snapshot/atomvm.py" $<TARGET_FILE:athrill3>
            "${CMAKE_CURRENT_SOURCE_DIR}/test/esp32c3/memory.txt" "${ATHRILL_DEVICE_DIR}/boards/esp32c3/esp32c3.dtb"
            "${RISCV_FIRMWARE_DIR}/esp32c3-atomvm-flash.bin" "${RISCV_FIRMWARE_DIR}/esp32c3-rom.elf" ${skip} --jit)
          set_tests_properties(snapshot-esp32c3-atomvm-jit-skip-${skip} PROPERTIES TIMEOUT 300)
        endif()
      endforeach()
      esp32c3_script(snapshot-esp32c3-wifi 600
        "${CMAKE_CURRENT_SOURCE_DIR}/test/esp32c3/wifi.py" $<TARGET_FILE:athrill3>
        "${CMAKE_CURRENT_SOURCE_DIR}/test/esp32c3/memory.txt" "${ATHRILL_DEVICE_DIR}/boards/esp32c3/esp32c3-wifi.dtb"
        "${RISCV_FIRMWARE_DIR}/esp32c3-atomvm-flash.bin" "${RISCV_FIRMWARE_DIR}/esp32c3-rom.elf" snapshot)
      if(ATHRILL_ENABLE_POLL_FAST_FORWARD)
        esp32c3_script(snapshot-esp32c3-atomvm-poll 300
          "${CMAKE_CURRENT_SOURCE_DIR}/test/snapshot/atomvm.py" $<TARGET_FILE:athrill3>
          "${CMAKE_CURRENT_SOURCE_DIR}/test/esp32c3/memory.txt" "${ATHRILL_DEVICE_DIR}/boards/esp32c3/esp32c3.dtb"
          "${RISCV_FIRMWARE_DIR}/esp32c3-atomvm-flash.bin" "${RISCV_FIRMWARE_DIR}/esp32c3-rom.elf" 1 --poll)
      endif()
    endif()
    if(RISCV_ESP32C3)
      set(_machine_config "${CMAKE_BINARY_DIR}/esp32c3-device-config.txt")
      set(_machine_memory_a "${CMAKE_CURRENT_SOURCE_DIR}/test/esp32c3/memory.txt")
      set(_machine_memory_b "${_machine_memory_a}")
      riscv_test_program(_machine_elf_a esp32c3-uart-test.elf)
      riscv_test_program(_machine_elf_b esp32c3-interrupt-test.elf)
      add_test(NAME machines-clock COMMAND Python3::Interpreter -B
        "${CMAKE_CURRENT_SOURCE_DIR}/test/machine/run.py" pair
        $<TARGET_FILE:athrill3> $<TARGET_FILE:athrill-machine-test> "${_machine_config}"
        "${_machine_memory_a}" "${_clock_elf}" "${_machine_memory_b}" "${_machine_elf_b}")
      add_test(NAME machines-reset COMMAND Python3::Interpreter -B
        "${CMAKE_CURRENT_SOURCE_DIR}/test/machine/run.py" pair
        $<TARGET_FILE:athrill3> $<TARGET_FILE:athrill-machine-test> "${_machine_config}"
        "${_machine_memory_a}" "${_reset_elf}" "${_machine_memory_b}" "${_machine_elf_b}")
    elseif(RISCV_ERBIUM_COMPAT)	# both programs check Erbium's behaviour
      set(_machine_config "${CMAKE_BINARY_DIR}/rv64-machine-config.txt")
      file(WRITE "${_machine_config}" "DEBUG_FUNC_ENABLE_SKIP_CLOCK 1\n")
      set(_machine_memory_a "${CMAKE_CURRENT_SOURCE_DIR}/test/rv64i/memory.txt")
      set(_machine_memory_b "${CMAKE_CURRENT_SOURCE_DIR}/test/rv64f/memory.txt")
      riscv_test_program(_machine_elf_a rv64i-selftest.elf)
      riscv_test_program(_machine_elf_b rv64f-selftest-erbium.elf)
    endif()
    if(_machine_elf_a)
      add_executable(athrill-machine-test test/machine/run.cpp)
      riscv_target(athrill-machine-test)
      riscv_link_simulator(athrill-machine-test)
      set(machine_modes pair repeat failure)
      if(ATHRILL_ENABLE_JIT)
        list(APPEND machine_modes repeat-jit repeat-mixed failure-jit)
        if(RISCV_ESP32C3)
          list(APPEND machine_modes pair-jit)
        endif()
      endif()
      foreach(mode IN LISTS machine_modes)
        add_test(NAME machines-${mode} COMMAND Python3::Interpreter -B
          "${CMAKE_CURRENT_SOURCE_DIR}/test/machine/run.py" ${mode}
          $<TARGET_FILE:athrill3> $<TARGET_FILE:athrill-machine-test> "${_machine_config}"
          "${_machine_memory_a}" "${_machine_elf_a}" "${_machine_memory_b}" "${_machine_elf_b}")
        set_tests_properties(machines-${mode} PROPERTIES TIMEOUT 180)
      endforeach()
    endif()
  endif()
  if(RISCV_XLEN STREQUAL "64" AND Python3_FOUND AND (RISCV_FIRMWARE_TESTS OR EXISTS "${RISCV_FIRMWARE_DIR}/rv64i-selftest.elf"))
    add_test(NAME athrill-malformed-elf COMMAND Python3::Interpreter
      "${ATHRILL_SOURCE_DIR}/test/malformed_elf_test.py"
      --athrill $<TARGET_FILE:athrill3>
      --memory "${CMAKE_CURRENT_SOURCE_DIR}/test/rv64i/memory.txt"
      --elf "${RISCV_FIRMWARE_DIR}/rv64i-selftest.elf")
    add_test(NAME firmware-pmp-decode-cache COMMAND Python3::Interpreter "${_runner}"
      --athrill $<TARGET_FILE:athrill3>
      --memory "${CMAKE_CURRENT_SOURCE_DIR}/test/rv64i/memory.txt"
      --elf "${RISCV_FIRMWARE_DIR}/pmp-decode-cache-test.elf" --clocks 1000000)
    add_test(NAME firmware-csr-write COMMAND Python3::Interpreter "${_runner}"
      --athrill $<TARGET_FILE:athrill3>
      --memory "${CMAKE_CURRENT_SOURCE_DIR}/test/rv64i/memory.txt"
      --elf "${RISCV_FIRMWARE_DIR}/csr-write-test.elf" --clocks 1000000)
    add_test(NAME firmware-mpu-region COMMAND Python3::Interpreter "${_runner}"
      --athrill $<TARGET_FILE:athrill3>
      --memory "${CMAKE_CURRENT_SOURCE_DIR}/test/mpu/memory.txt"
      --elf "${RISCV_FIRMWARE_DIR}/mpu-region-test.elf" --clocks 1000000)
    add_test(NAME firmware-fetch-boundary COMMAND Python3::Interpreter "${_runner}"
      --athrill $<TARGET_FILE:athrill3>
      --memory "${CMAKE_CURRENT_SOURCE_DIR}/test/fetch/memory.txt"
      --elf "${RISCV_FIRMWARE_DIR}/fetch-boundary-test.elf" --clocks 1000000)
    if(RISCV_ERBIUM_COMPAT)
      add_test(NAME firmware-rv64i-selftest COMMAND Python3::Interpreter "${_runner}"
        --athrill $<TARGET_FILE:athrill3>
        --memory "${CMAKE_CURRENT_SOURCE_DIR}/test/rv64i/memory.txt"
        --elf "${RISCV_FIRMWARE_DIR}/rv64i-selftest.elf" --clocks 3000000)
      add_test(NAME firmware-rv64f-selftest COMMAND Python3::Interpreter "${_runner}"
        --athrill $<TARGET_FILE:athrill3>
        --memory "${CMAKE_CURRENT_SOURCE_DIR}/test/rv64f/memory.txt"
        --elf "${RISCV_FIRMWARE_DIR}/rv64f-selftest-erbium.elf" --clocks 3000000)
      # GDB remote debugging with 64-bit addresses (test/gdb), when gdb-multiarch is installed.
      if(ATHRILL_ENABLE_GDB_RSP)
        find_program(RISCV_TEST_GDB NAMES gdb-multiarch riscv64-unknown-elf-gdb)
        if(RISCV_TEST_GDB)
          add_test(NAME gdb-remote-64bit
            COMMAND sh "${ATHRILL_TARGET_SOURCE_DIR}/../test/gdb/run.sh" $<TARGET_FILE:athrill3>
                    "${RISCV_TEST_GDB}" "${RISCV_FIRMWARE_DIR}/rv64i-selftest.elf" 23458)
          set_tests_properties(gdb-remote-64bit PROPERTIES PASS_REGULAR_EXPRESSION "\nPASS" TIMEOUT 60)
        endif()
      endif()
      add_test(NAME firmware-erbium-devices COMMAND Python3::Interpreter "${_runner}"
        --athrill $<TARGET_FILE:athrill3>
        --memory "${_erbium}/memory.txt" --device-config "${_erbium_config}"
        --elf "${RISCV_FIRMWARE_DIR}/erbium-device-test.elf"
        --command "serial 0 Z" --command cont --timeout 30)
    else()
      add_test(NAME firmware-rv64f-selftest COMMAND Python3::Interpreter "${_runner}"
        --athrill $<TARGET_FILE:athrill3>
        --memory "${CMAKE_CURRENT_SOURCE_DIR}/test/rv64f/memory.txt"
        --elf "${RISCV_FIRMWARE_DIR}/rv64f-selftest-standard.elf" --clocks 3000000)
    endif()
  elseif(RISCV_XLEN STREQUAL "64")
    message(WARNING "Firmware tests are NOT registered: build them with "
      "test/build-firmware.sh ${RISCV_FIRMWARE_DIR} or configure with -DRISCV_FIRMWARE_TESTS=ON")
  endif()
  if(RISCV_XLEN STREQUAL "64" AND Python3_FOUND AND RISCV_ERBIUM_COMPAT AND NUTTX_ELF AND EXISTS "${NUTTX_ELF}")
    add_test(NAME firmware-nuttx-nsh COMMAND Python3::Interpreter "${_runner}"
      --athrill $<TARGET_FILE:athrill3>
      --memory "${_erbium}/memory.txt" --device-config "${_erbium_config}"
      --elf "${NUTTX_ELF}" --command "serial 0 help\\n" --command cont
      --expect "Builtin Apps:" --timeout 60)
    # The same without the debugger (-t): the UART input comes from a file.
    file(READ "${_erbium_config}" _erbium_device_config)
    file(WRITE "${CMAKE_BINARY_DIR}/nuttx-file-input-device-config.txt"
      "${_erbium_device_config}DEVICE_CONFIG_ERBIUM_UART_RX_FILE ${_erbium}/nsh_help_input.txt\n")
    add_test(NAME firmware-nuttx-nsh-file-input COMMAND Python3::Interpreter "${_runner}"
      --athrill $<TARGET_FILE:athrill3>
      --memory "${_erbium}/memory.txt"
      --device-config "${CMAKE_BINARY_DIR}/nuttx-file-input-device-config.txt"
      --elf "${NUTTX_ELF}" --clocks 10000000000 --expect "Builtin Apps:" --timeout 60)
  endif()
endif()

message(STATUS "Athrill target: RV${RISCV_XLEN}${RISCV_ISA} + Zicsr/Zifencei (Erbium compat: ${RISCV_ERBIUM_COMPAT})")
message(STATUS "Athrill EXDEV: ${ATHRILL_ENABLE_EXDEV}")
message(STATUS "Athrill Hakoniwa: ${ATHRILL_ENABLE_HAKONIWA}")
