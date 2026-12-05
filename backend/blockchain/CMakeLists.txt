# Blockchain Integration Library (BlockCypher API)

if(BLOCKCYPHER_AVAILABLE)
  message(STATUS "Building BlockCypher API integration")

  # Central transport policy for all outbound HTTP. Feature code must use this
  # target rather than calling cpr/libcurl directly.
  add_library(TransportSecurity STATIC
    "TransportSecurity.cpp"
    "include/TransportSecurity.h"
  )
  target_include_directories(TransportSecurity PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
    "${CMAKE_SOURCE_DIR}/backend/core/include"
  )
  target_link_libraries(TransportSecurity PUBLIC cpr::cpr Crypto)

  add_library(BlockCypher STATIC
    "BlockCypher.cpp"
    "BitcoinProvider.cpp"
    "include/BlockCypher.h"
    "include/BitcoinProvider.h"
  )
  target_include_directories(BlockCypher PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
    "${CMAKE_SOURCE_DIR}/backend/repository/include"
  )
  target_link_libraries(BlockCypher PRIVATE cpr::cpr nlohmann_json::nlohmann_json Repository Crypto TransportSecurity)

  # Price Service Library
  message(STATUS "Building Price Service")
  add_library(PriceService STATIC
    "PriceService.cpp"
    "include/PriceService.h"
  )
  target_include_directories(PriceService PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
    "${CMAKE_SOURCE_DIR}/backend/repository/include"
  )
  target_link_libraries(PriceService PRIVATE cpr::cpr nlohmann_json::nlohmann_json Repository TransportSecurity)

  # Ethereum Service Library
  message(STATUS "Building Ethereum Service")
  add_library(EthereumService STATIC
    "EthereumService.cpp"
    "include/EthereumService.h"
  )
  target_include_directories(EthereumService PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
    "${CMAKE_SOURCE_DIR}/backend/repository/include"
  )
  target_link_libraries(EthereumService PRIVATE cpr::cpr nlohmann_json::nlohmann_json RLPEncoder Crypto Repository TransportSecurity)
else()
  message(STATUS "BlockCypher API will not be built - dependencies not found")
  message(STATUS "Run 'vcpkg install' to install dependencies: cpr, nlohmann-json")
endif()
