# Test Utilities Library
add_library(TestUtils STATIC
  "src/TestUtils.cpp"
)
target_include_directories(TestUtils PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}/include"
)
target_link_libraries(TestUtils PRIVATE Auth Crypto Database Repository SharedSymbols)
if(TARGET WalletAPI)
  target_link_libraries(TestUtils PRIVATE WalletAPI)
endif()

set(TEST_SUPPORT_LIBS
  Auth
  Crypto
  Database
  Repository
  SharedSymbols
  SecureCredentialStore
  QRGenerator
  RLPEncoder
)
if(TARGET WalletAPI)
  list(APPEND TEST_SUPPORT_LIBS WalletAPI)
endif()

function(configure_criptogualet_test target_name)
  target_include_directories(${target_name} PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
  )
  target_link_libraries(${target_name} PRIVATE TestUtils ${TEST_SUPPORT_LIBS})

  # Explicitly link secp256k1 if the test needs raw access (like test_integration_sovereign)
  if(TARGET unofficial::secp256k1)
    target_link_libraries(${target_name} PRIVATE unofficial::secp256k1)
  endif()

  if(WIN32)
    target_link_libraries(${target_name} PRIVATE ws2_32 wsock32 bcrypt crypt32)
  endif()

  if(MSVC OR (CMAKE_CXX_COMPILER_ID MATCHES "Clang" AND WIN32))
    target_compile_options(${target_name} PRIVATE /W4 /Wall)
  else()
    target_compile_options(${target_name} PRIVATE -Wall -Wextra)
  endif()
endfunction()

function(add_criptogualet_test target_name source_file)
  add_executable(${target_name} ${source_file})
  configure_criptogualet_test(${target_name})
  add_test(NAME ${target_name} COMMAND ${target_name})
endfunction()

function(add_criptogualet_tool target_name source_file)
  add_executable(${target_name} ${source_file})
  configure_criptogualet_test(${target_name})
endfunction()

# Session Test Executables
add_criptogualet_test(test_session_consolidated "test_session_consolidated.cpp")
add_criptogualet_test(test_segwit "test_segwit.cpp")
add_criptogualet_test(test_rbf_cpfp "test_rbf_cpfp.cpp")
add_criptogualet_test(test_ethereum_robustness "test_ethereum_robustness.cpp")

# Consolidated repository tests
add_criptogualet_test(test_repository_consolidated "test_repository_consolidated.cpp")
add_criptogualet_test(test_signing_robustness "test_signing_robustness.cpp")
add_criptogualet_test(test_integration_sovereign "test_integration_sovereign.cpp")

# Post-quantum readiness / crypto-agility checks
add_criptogualet_test(test_crypto_policy "test_crypto_policy.cpp")
if(TARGET TransportSecurity)
  add_criptogualet_test(test_transport_security "test_transport_security.cpp")
  target_link_libraries(test_transport_security PRIVATE TransportSecurity)
endif()

# Additional test executables (launch manually / set as startup)
add_criptogualet_tool(test_password_verification "test_password_verification.cpp")
add_criptogualet_tool(test_wallet_chains "test_wallet_chains.cpp")
add_criptogualet_tool(test_secure_seed "test_secure_seed.cpp")
add_criptogualet_tool(test_bip39 "test_bip39.cpp")
add_criptogualet_tool(test_security_enhancements "test_security_enhancements.cpp")
add_criptogualet_tool(test_database "test_database.cpp")
add_criptogualet_tool(test_2fa "test_2fa.cpp")

if(TARGET BlockCypher)
  add_criptogualet_tool(test_blockcypher_api "test_blockcypher_api.cpp")
  target_link_libraries(test_blockcypher_api PRIVATE BlockCypher)
  target_link_libraries(test_signing_robustness PRIVATE BlockCypher EthereumService)
endif()

# Custom target to run all session tests
add_custom_target(run_all_session_tests
    COMMAND test_session_consolidated
    COMMENT "Run all session management tests"
    DEPENDS test_session_consolidated
)

# -----------------------------------------------------------------------------
# Fuzzing Support
# -----------------------------------------------------------------------------
# Add fuzzing subdirectory only when explicitly enabled
# Note: ENABLE_FUZZING option and sanitizer flags are configured in main CMakeLists.txt
if(ENABLE_FUZZING)
  message(STATUS "Adding fuzzing subdirectory")
  add_subdirectory(fuzzing)
endif()

# -----------------------------------------------------------------------------
# Installation - Bundle test executables for QtTestConsole diagnostics
# -----------------------------------------------------------------------------
# These executables are needed by the "System Diagnostics & Security Verification"
# feature in the Qt GUI (QtTestConsole.cpp)

if(WIN32)
  set(TEST_EXE_SUFFIX ".exe")
endif()

# Install test executables to bin directory
set(TEST_EXECUTABLES
  test_wallet_chains
  test_secure_seed
  test_bip39
  test_database
  test_repository_consolidated
)

if(TARGET BlockCypher)
  list(APPEND TEST_EXECUTABLES test_blockcypher_api)
endif()

foreach(TEST_TARGET ${TEST_EXECUTABLES})
  if(TARGET ${TEST_TARGET})
    install(TARGETS ${TEST_TARGET}
            RUNTIME DESTINATION bin
            COMPONENT Runtime)
  endif()
endforeach()
