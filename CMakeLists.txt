cmake_minimum_required(VERSION 3.10)
project(mariadb C CXX)

set(CMAKE_CXX_STANDARD 14)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(MARIADB_ROOT "/opt/mariadb32" CACHE PATH "")
set(OPENSSL_ROOT "/opt/openssl32" CACHE PATH "")
set(AMXX_SDK_ROOT "/opt/amxmodx/public" CACHE PATH "")
set(HLSDK_ROOT "/opt/hlsdk" CACHE PATH "")
set(METAMOD_ROOT "/opt/metamod" CACHE PATH "")

foreach(REQ
	"${AMXX_SDK_ROOT}/sdk/amxxmodule.h"
	"${AMXX_SDK_ROOT}/sdk/amxxmodule.cpp"
	"${HLSDK_ROOT}/dlls/extdll.h"
	"${METAMOD_ROOT}/metamod/meta_api.h"
	"${MARIADB_ROOT}/lib/libmariadbclient.a"
	"${OPENSSL_ROOT}/lib/libssl.a"
)
	if(NOT EXISTS "${REQ}")
		message(FATAL_ERROR "Missing dependency: ${REQ} (build with build.sh)")
	endif()
endforeach()

set(MARIADB_SOURCES
	src/module.cpp
	src/settings.cpp
	src/handles.cpp
	src/driver.cpp
	src/pool.cpp
	src/worker.cpp
	src/natives_sqlx.cpp
	src/natives_dbi.cpp
	${AMXX_SDK_ROOT}/sdk/amxxmodule.cpp
)
set_source_files_properties(${AMXX_SDK_ROOT}/sdk/amxxmodule.cpp PROPERTIES COMPILE_OPTIONS "-w")

set(MARIADB_LIBS
	${MARIADB_ROOT}/lib/libmariadbclient.a
	${OPENSSL_ROOT}/lib/libssl.a
	${OPENSSL_ROOT}/lib/libcrypto.a
	pthread dl m
)

set(MARIADB_INCLUDES
	${AMXX_SDK_ROOT}/sdk
	${AMXX_SDK_ROOT}
	${METAMOD_ROOT}/metamod
	${HLSDK_ROOT}/common
	${HLSDK_ROOT}/dlls
	${HLSDK_ROOT}/engine
	${HLSDK_ROOT}/game_shared
	${HLSDK_ROOT}/public
	${HLSDK_ROOT}/pm_shared
	${MARIADB_ROOT}/include
)

set(MARIADB_DEFINES
	LINUX _LINUX POSIX
	HAVE_STDINT_H
	PAWN_CELL_SIZE=32
	NO_ALLOC_OVERRIDES
	_FILE_OFFSET_BITS=64
	stricmp=strcasecmp
	strcmpi=strcasecmp
)

add_library(mariadb MODULE ${MARIADB_SOURCES})

target_include_directories(mariadb PRIVATE src)
target_include_directories(mariadb SYSTEM PRIVATE ${MARIADB_INCLUDES})

target_compile_definitions(mariadb PRIVATE ${MARIADB_DEFINES} _FORTIFY_SOURCE=2)

target_compile_options(mariadb PRIVATE
	-m32 -O2 -fPIC
	-fstack-protector-strong
	-fvisibility=hidden -fvisibility-inlines-hidden
	-Wall -Wextra -Wno-unused-parameter -Wno-write-strings
)

target_link_options(mariadb PRIVATE
	-m32
	-static-libgcc -static-libstdc++
	-Wl,--exclude-libs,ALL
	-Wl,-z,relro,-z,now
	-Wl,-z,nodelete
	-Wl,--version-script=${CMAKE_CURRENT_SOURCE_DIR}/src/exports.map
)
set_property(TARGET mariadb APPEND PROPERTY LINK_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/src/exports.map)

target_link_libraries(mariadb PRIVATE ${MARIADB_LIBS})

set_target_properties(mariadb PROPERTIES
	PREFIX ""
	OUTPUT_NAME "mysql_amxx_i386"
	SUFFIX ".so"
)

add_custom_command(TARGET mariadb POST_BUILD COMMAND strip --strip-unneeded $<TARGET_FILE:mariadb> VERBATIM)

option(MARIADB_BUILD_TESTS "Build and run the native test harness after the module" ON)
option(MARIADB_SANITIZE "Build the test harness with AddressSanitizer and UBSan" ON)

set(MARIADB_FUZZ_SEED "1" CACHE STRING "Seed for the native fuzzer")
set(MARIADB_FUZZ_ITERS "1000" CACHE STRING "Fuzzer runs per target")
set(MARIADB_AMXXPC_DIR "/opt/amxxpc" CACHE PATH "")
set(MARIADB_ORIGINAL "/opt/original/mysql_amxx_i386.so" CACHE FILEPATH "")
set(MARIADB_PLUGIN_OUT "${CMAKE_CURRENT_BINARY_DIR}/mariadb_test.amxx" CACHE FILEPATH "")
set(MARIADB_BENCH_OUT "${CMAKE_CURRENT_BINARY_DIR}/mariadb_bench.amxx" CACHE FILEPATH "")

if(MARIADB_BUILD_TESTS)
	enable_testing()

	foreach(T mariadb_harness mariadb_fuzz)
		if(T STREQUAL "mariadb_harness")
			add_executable(${T} ${MARIADB_SOURCES} test/harness.cpp)
		else()
			add_executable(${T} ${MARIADB_SOURCES} test/fuzz.cpp)
		endif()
		target_include_directories(${T} PRIVATE src test)
		target_include_directories(${T} SYSTEM PRIVATE ${MARIADB_INCLUDES})
		target_compile_definitions(${T} PRIVATE ${MARIADB_DEFINES} MODULE_LINKED)
		target_compile_options(${T} PRIVATE
			-m32 -O1 -g1 -fno-omit-frame-pointer
			-Wall -Wextra -Wno-unused-parameter -Wno-write-strings -Wno-unused-function
		)
		target_link_options(${T} PRIVATE -m32)
		if(MARIADB_SANITIZE)
			target_compile_options(${T} PRIVATE -fsanitize=address,undefined -fno-sanitize=vptr -fno-sanitize-recover=all)
			target_link_options(${T} PRIVATE -fsanitize=address,undefined)
		endif()
		target_link_libraries(${T} PRIVATE ${MARIADB_LIBS})
	endforeach()

	foreach(T mariadb_load_check mariadb_so_check)
		if(T STREQUAL "mariadb_load_check")
			add_executable(${T} test/load_check.cpp)
		else()
			add_executable(${T} test/harness.cpp)
		endif()
		target_include_directories(${T} PRIVATE src test)
		target_include_directories(${T} SYSTEM PRIVATE ${MARIADB_INCLUDES})
		target_compile_definitions(${T} PRIVATE ${MARIADB_DEFINES})
		target_compile_options(${T} PRIVATE -m32 -O1 -Wall -Wextra -Wno-unused-parameter -Wno-write-strings -Wno-unused-function)
		target_link_options(${T} PRIVATE -m32 -static-libgcc -static-libstdc++)
		target_link_libraries(${T} PRIVATE pthread dl)
	endforeach()

	if(NOT EXISTS "${MARIADB_AMXXPC_DIR}/amxxpc")
		message(FATAL_ERROR "Missing dependency: ${MARIADB_AMXXPC_DIR}/amxxpc (build with build.sh)")
	endif()

	set(WITH_DB ${CMAKE_CURRENT_SOURCE_DIR}/test/with_db.sh)

	add_custom_target(mariadb_check ALL
		COMMAND ${CMAKE_COMMAND} -E echo "==== [1/5] native tests ===="
		COMMAND ${WITH_DB} $<TARGET_FILE:mariadb_harness>
		COMMAND ${CMAKE_COMMAND} -E echo "==== [2/5] native fuzzing ===="
		COMMAND ${WITH_DB} $<TARGET_FILE:mariadb_fuzz> ${MARIADB_FUZZ_SEED} ${MARIADB_FUZZ_ITERS}
		COMMAND ${CMAKE_COMMAND} -E echo "==== [3/5] module load check ===="
		COMMAND $<TARGET_FILE:mariadb_load_check> $<TARGET_FILE:mariadb> ${MARIADB_ORIGINAL}
		COMMAND ${CMAKE_COMMAND} -E echo "==== [4/5] shipped module and original module ===="
		COMMAND ${WITH_DB} $<TARGET_FILE:mariadb_so_check> $<TARGET_FILE:mariadb> ${MARIADB_ORIGINAL}
		COMMAND ${CMAKE_COMMAND} -E echo "==== [5/5] plugin compile ===="
		COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/test/compile_plugin.sh ${MARIADB_AMXXPC_DIR}
			${CMAKE_CURRENT_SOURCE_DIR}/test/mariadb_test.sma ${MARIADB_AMXXPC_DIR}/include ${MARIADB_PLUGIN_OUT}
		COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/test/compile_plugin.sh ${MARIADB_AMXXPC_DIR}
			${CMAKE_CURRENT_SOURCE_DIR}/test/mariadb_bench.sma ${MARIADB_AMXXPC_DIR}/include ${MARIADB_BENCH_OUT}
		USES_TERMINAL
		VERBATIM
	)

	add_dependencies(mariadb_check mariadb mariadb_harness mariadb_fuzz mariadb_load_check mariadb_so_check)
endif()
