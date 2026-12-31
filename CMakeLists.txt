cmake_minimum_required(VERSION 3.20)
project(feyrn VERSION 2.1.0 LANGUAGES CXX)

find_package(Threads REQUIRED)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_library(feyrn-core INTERFACE)
target_sources(feyrn-core INTERFACE
        ${CMAKE_CURRENT_SOURCE_DIR}/libs/feyrn-core/include/feyrn/core/Span.h
        ${CMAKE_CURRENT_SOURCE_DIR}/libs/feyrn-core/include/feyrn/core/Diagnostics.hpp
        ${CMAKE_CURRENT_SOURCE_DIR}/libs/feyrn-core/include/feyrn/core/Target.hpp
        ${CMAKE_CURRENT_SOURCE_DIR}/libs/feyrn-core/include/feyrn/core/Platform.hpp
        ${CMAKE_CURRENT_SOURCE_DIR}/libs/feyrn-core/include/feyrn/core/PropsConfig.hpp
        ${CMAKE_CURRENT_SOURCE_DIR}/libs/feyrn-core/include/feyrn/core/PackageFetcher.hpp
        ${CMAKE_CURRENT_SOURCE_DIR}/libs/feyrn-core/include/feyrn/core/ProjectTemplate.hpp
        ${CMAKE_CURRENT_SOURCE_DIR}/libs/feyrn-core/include/feyrn/core/StdlibLoader.hpp
)
target_include_directories(feyrn-core INTERFACE
        ${CMAKE_CURRENT_SOURCE_DIR}/libs/feyrn-core/include
)
target_compile_definitions(feyrn-core INTERFACE
        FEYRN_VERSION="${PROJECT_VERSION}"
)

add_library(feyrn-frontend STATIC
        libs/feyrn-frontend/include/feyrn/frontend/Token.hpp
        libs/feyrn-frontend/include/feyrn/frontend/Lexer.hpp
        libs/feyrn-frontend/include/feyrn/frontend/Ast.hpp
        libs/feyrn-frontend/include/feyrn/frontend/AstCloner.hpp
        libs/feyrn-frontend/include/feyrn/frontend/Parser.hpp
        libs/feyrn-frontend/include/feyrn/frontend/CHeaderParser.hpp
        libs/feyrn-frontend/include/feyrn/frontend/CppBridgeGen.hpp
        libs/feyrn-frontend/src/Lexer.cpp
        libs/feyrn-frontend/src/Parser.cpp
)
target_include_directories(feyrn-frontend PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/libs/feyrn-frontend/include
)
target_link_libraries(feyrn-frontend PUBLIC feyrn-core)

add_library(feyrn-sema STATIC
        libs/feyrn-sema/include/feyrn/sema/Types.hpp
        libs/feyrn-sema/include/feyrn/sema/Marks.hpp
        libs/feyrn-sema/include/feyrn/sema/SemaContext.hpp
        libs/feyrn-sema/include/feyrn/sema/TypeChecker.hpp
        libs/feyrn-sema/include/feyrn/sema/FlowAnalyzer.hpp
        libs/feyrn-sema/src/TypeChecker.cpp
        libs/feyrn-sema/src/FlowAnalyzer.cpp
)
target_include_directories(feyrn-sema PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/libs/feyrn-sema/include
)
target_link_libraries(feyrn-sema PUBLIC feyrn-frontend)

add_library(feyrn-ir STATIC
        libs/feyrn-ir/include/feyrn/ir/Bytecode.hpp
        libs/feyrn-ir/include/feyrn/ir/Compiler.hpp
        libs/feyrn-ir/include/feyrn/ir/Optimizer.hpp
        libs/feyrn-ir/include/feyrn/ir/Serializer.hpp
        libs/feyrn-ir/src/Compiler.cpp
)
target_include_directories(feyrn-ir PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/libs/feyrn-ir/include
)
target_link_libraries(feyrn-ir PUBLIC feyrn-sema)

add_library(feyrn-vm STATIC
        libs/feyrn-vm/include/feyrn/vm/StringFrame.hpp
        libs/feyrn-vm/include/feyrn/vm/Heap.hpp
        libs/feyrn-vm/include/feyrn/vm/Vm.hpp
        libs/feyrn-vm/include/feyrn/vm/MarkProcessorBridge.hpp
        libs/feyrn-vm/include/feyrn/vm/SqliteEngine.hpp
        libs/feyrn-vm/include/feyrn/vm/MysqlEngine.hpp
        libs/feyrn-vm/include/feyrn/vm/PostgresEngine.hpp
        libs/feyrn-vm/include/feyrn/vm/CryptoEngine.hpp
        libs/feyrn-vm/src/Vm.cpp
)
target_include_directories(feyrn-vm PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/libs/feyrn-vm/include
)
if (WIN32)
    target_link_libraries(feyrn-vm PUBLIC feyrn-ir Threads::Threads ws2_32)
elseif (ANDROID)
    target_link_libraries(feyrn-vm PUBLIC feyrn-ir Threads::Threads ${CMAKE_DL_LIBS} log)
else()
    target_link_libraries(feyrn-vm PUBLIC feyrn-ir Threads::Threads ${CMAKE_DL_LIBS})
endif()

find_package(OpenSSL QUIET)
if (OpenSSL_FOUND)
    target_link_libraries(feyrn-vm PUBLIC OpenSSL::SSL OpenSSL::Crypto)
    target_compile_definitions(feyrn-vm PUBLIC FEYRN_HAVE_OPENSSL=1)
endif()

find_package(PkgConfig QUIET)
if (PkgConfig_FOUND)
    pkg_check_modules(SODIUM QUIET IMPORTED_TARGET libsodium)
    if (SODIUM_FOUND)
        target_link_libraries(feyrn-vm PUBLIC PkgConfig::SODIUM)
        target_compile_definitions(feyrn-vm PUBLIC FEYRN_HAVE_LIBSODIUM=1)
    endif()
    pkg_check_modules(LIBCRYPT QUIET IMPORTED_TARGET libxcrypt)
    if (LIBCRYPT_FOUND)
        target_link_libraries(feyrn-vm PUBLIC PkgConfig::LIBCRYPT)
        target_compile_definitions(feyrn-vm PUBLIC FEYRN_HAVE_LIBCRYPT=1)
    endif()
endif()
if (NOT LIBCRYPT_FOUND AND NOT WIN32)
    find_library(LIBCRYPT_LIB crypt)
    if (LIBCRYPT_LIB)
        target_link_libraries(feyrn-vm PUBLIC ${LIBCRYPT_LIB})
        target_compile_definitions(feyrn-vm PUBLIC FEYRN_HAVE_LIBCRYPT=1)
    endif()
endif()

add_library(feyrn-rt STATIC
        libs/feyrn-rt/include/feyrn/rt/FeyrnRt.h
        libs/feyrn-rt/src/FeyrnRt.cpp
)
target_include_directories(feyrn-rt PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/libs/feyrn-rt/include
)
target_link_libraries(feyrn-rt PUBLIC feyrn-vm)

add_library(feyrn-backend STATIC
        libs/feyrn-backend/include/feyrn/backend/JitEngine.hpp
        libs/feyrn-backend/include/feyrn/backend/LlvmAotEmitter.hpp
        libs/feyrn-backend/include/feyrn/backend/CrossToolchain.hpp
        libs/feyrn-backend/src/JitEngine.cpp
        libs/feyrn-backend/src/LlvmAotEmitter.cpp
        libs/feyrn-backend/src/CrossToolchain.cpp
)
target_include_directories(feyrn-backend PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/libs/feyrn-backend/include
)
target_link_libraries(feyrn-backend PUBLIC feyrn-rt)
target_compile_definitions(feyrn-backend PRIVATE
        FEYRN_RT_LIB_PATH="$<TARGET_FILE:feyrn-rt>"
        FEYRN_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
)

option(FEYRN_BUILD_CLI "Build the fy CLI executable" ON)
option(FEYRN_BUILD_TESTS "Build the fy_tests test suite" ON)

if (FEYRN_BUILD_CLI)
    add_executable(fy apps/feyrn-cli/src/main.cpp)
    target_link_libraries(fy PRIVATE feyrn-backend)
    target_compile_definitions(fy PRIVATE FEYRN_STDLIB_DIR="${CMAKE_CURRENT_SOURCE_DIR}/stdlib")
endif()

if (FEYRN_BUILD_TESTS)
    enable_testing()
    add_executable(fy_tests tests/main.cpp)
    target_link_libraries(fy_tests PRIVATE feyrn-backend)
    target_compile_definitions(fy_tests PRIVATE FEYRN_STDLIB_DIR="${CMAKE_CURRENT_SOURCE_DIR}/stdlib")
    add_test(NAME feyrn_suite COMMAND fy_tests)
endif()

if (CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(feyrn-frontend PRIVATE -Wall -Wextra -Wpedantic)
    target_compile_options(feyrn-sema PRIVATE -Wall -Wextra -Wpedantic)
    target_compile_options(feyrn-ir PRIVATE -Wall -Wextra -Wpedantic)
    target_compile_options(feyrn-vm PRIVATE -Wall -Wextra -Wpedantic)
    target_compile_options(feyrn-rt PRIVATE -Wall -Wextra -Wpedantic)
    target_compile_options(feyrn-backend PRIVATE -Wall -Wextra -Wpedantic)
    if (FEYRN_BUILD_CLI)
        target_compile_options(fy PRIVATE -Wall -Wextra -Wpedantic)
    endif()
    if (FEYRN_BUILD_TESTS)
        target_compile_options(fy_tests PRIVATE -Wall -Wextra -Wpedantic)
    endif()
endif()

include(GNUInstallDirs)
install(TARGETS fy RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(DIRECTORY stdlib/ DESTINATION ${CMAKE_INSTALL_DATADIR}/feyrn/stdlib)
