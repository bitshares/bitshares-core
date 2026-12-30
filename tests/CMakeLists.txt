file(GLOB COMMON_SOURCES "common/*.cpp")
file(GLOB COMMON_HEADERS "common/*.hpp")

add_library( database_fixture
             ${COMMON_SOURCES}
             ${COMMON_HEADERS}
           )
target_link_libraries( database_fixture PUBLIC graphene_es_objects graphene_app graphene_egenesis_none )
target_include_directories( database_fixture
                            PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/common" )

find_package( Gperftools QUIET )
if( GPERFTOOLS_FOUND )
    message( STATUS "Found gperftools; compiling tests with TCMalloc")
    list( APPEND PLATFORM_SPECIFIC_LIBS tcmalloc )
endif()

file(GLOB UNIT_TESTS "tests/*.cpp")
add_executable( chain_test ${UNIT_TESTS}
                         tests/p2p_pq_tests.cpp
                         tests/p2p_node_tests.cpp )
target_link_libraries( chain_test database_fixture
                       graphene_witness graphene_wallet graphene_app ${PLATFORM_SPECIFIC_LIBS} )
# Set working directory for tests to find fixtures
set_target_properties( chain_test PROPERTIES
    VS_DEBUGGER_WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
    XCODE_ATTRIBUTE_DEFAULT_WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
)

# Add test with working directory
add_test( NAME chain_test COMMAND chain_test
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
)
if(MSVC)
  set_source_files_properties( tests/serialization_tests.cpp PROPERTIES COMPILE_FLAGS "/bigobj" )
  set_source_files_properties( tests/common/database_fixture.cpp PROPERTIES COMPILE_FLAGS "/bigobj" )
endif(MSVC)

file(GLOB PERFORMANCE_TESTS "performance/*.cpp")
add_executable( performance_test ${PERFORMANCE_TESTS} )
target_link_libraries( performance_test database_fixture ${PLATFORM_SPECIFIC_LIBS} )

file(GLOB APP_SOURCES "app/*.cpp")
add_executable( app_test ${APP_SOURCES} )
target_link_libraries( app_test graphene_app graphene_egenesis_none
                       ${PLATFORM_SPECIFIC_LIBS} )

file(GLOB CLI_SOURCES "cli/*.cpp")
add_executable( cli_test ${CLI_SOURCES} )
if(WIN32)
   list(APPEND PLATFORM_SPECIFIC_LIBS ws2_32)
endif()
target_link_libraries( cli_test graphene_wallet graphene_app graphene_egenesis_none
                       ${PLATFORM_SPECIFIC_LIBS} )
if(MSVC)
  set_source_files_properties( cli/main.cpp PROPERTIES COMPILE_FLAGS "/bigobj" )
endif(MSVC)

file(GLOB ES_SOURCES "elasticsearch/*.cpp")
add_executable( es_test ${ES_SOURCES} )
target_link_libraries( es_test database_fixture ${PLATFORM_SPECIFIC_LIBS} )
                       
# ---------------------------------------------------------------------------
# PQ codec fuzzer (libFuzzer). Clang only, ASan + UBSan.
# Enable with -DFC_PQ_FUZZ_TESTS=ON. Runs nightly in CI (see
# .github/workflows/fuzz.yml). Not part of the default build.
# ---------------------------------------------------------------------------
option(FC_PQ_FUZZ_TESTS "Build the PQ codec libFuzzer target (requires Clang)" OFF)

if(FC_PQ_FUZZ_TESTS)
  if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    message(FATAL_ERROR "FC_PQ_FUZZ_TESTS requires Clang (libFuzzer)")
  endif()

  add_executable(pq_codec_fuzz fuzz/pq_codec_fuzz.cpp)
  target_link_libraries(pq_codec_fuzz PRIVATE graphene_protocol fc)
  target_compile_options(pq_codec_fuzz PRIVATE
    -fsanitize=fuzzer,address,undefined -fno-omit-frame-pointer -g)
  target_link_options(pq_codec_fuzz PRIVATE
    -fsanitize=fuzzer,address,undefined -fno-omit-frame-pointer)

  # HF visitor fuzz test (HF-05): validates operation round-trip for all 86 tags
  add_executable(hf_visitor_fuzz fuzz/hf_visitor_fuzz.cpp)
  target_link_libraries(hf_visitor_fuzz PRIVATE graphene_protocol fc)
  target_compile_options(hf_visitor_fuzz PRIVATE
    -fsanitize=fuzzer,address,undefined -fno-omit-frame-pointer -g)
  target_link_options(hf_visitor_fuzz PRIVATE
    -fsanitize=fuzzer,address,undefined -fno-omit-frame-pointer)

endif()

# Prunable Witness Nodes conformance tests (standalone executables)
add_executable( cse_vectors_test cse_vectors/cpp_vectors.cpp )
target_link_libraries( cse_vectors_test graphene_chain ${PLATFORM_SPECIFIC_LIBS} )

add_executable( state_mmr_test cse_vectors/mmr_vectors.cpp )
target_link_libraries( state_mmr_test graphene_chain ${PLATFORM_SPECIFIC_LIBS} )

add_executable( snapshot_format_test cse_vectors/snapshot_vectors.cpp )
target_link_libraries( snapshot_format_test graphene_chain ${PLATFORM_SPECIFIC_LIBS} )

add_executable( anchor_test cse_vectors/anchor_tests.cpp )
target_link_libraries( anchor_test graphene_chain ${PLATFORM_SPECIFIC_LIBS} )

add_executable( stark_backend_test cse_vectors/stark_backend_test.cpp )
target_link_libraries( stark_backend_test graphene_chain ${PLATFORM_SPECIFIC_LIBS} )

add_executable( sync_protocol_test cse_vectors/sync_protocol_test.cpp )
target_link_libraries( sync_protocol_test graphene_chain ${PLATFORM_SPECIFIC_LIBS} )

add_executable( seed_pruning_test cse_vectors/seed_pruning_test.cpp )
target_link_libraries( seed_pruning_test graphene_chain ${PLATFORM_SPECIFIC_LIBS} )

add_executable( api_pruning_test cse_vectors/api_pruning_test.cpp )
target_link_libraries( api_pruning_test graphene_chain ${PLATFORM_SPECIFIC_LIBS} )

add_executable( rolling_pruning_test cse_vectors/rolling_pruning_test.cpp )
target_link_libraries( rolling_pruning_test graphene_chain ${PLATFORM_SPECIFIC_LIBS} )

# P2P history transport conformance tests
add_executable( p2p_history_packaging_test cse_vectors/p2p_history_packaging_test.cpp )
target_link_libraries( p2p_history_packaging_test graphene_chain ${PLATFORM_SPECIFIC_LIBS} )

add_executable( p2p_history_manifest_test cse_vectors/p2p_history_manifest_test.cpp )
target_link_libraries( p2p_history_manifest_test graphene_chain ${PLATFORM_SPECIFIC_LIBS} )

add_executable( p2p_history_compression_test cse_vectors/p2p_history_compression_test.cpp )
target_link_libraries( p2p_history_compression_test graphene_chain ${PLATFORM_SPECIFIC_LIBS} )

add_executable( p2p_history_p2p_test cse_vectors/p2p_history_p2p_test.cpp )
target_link_libraries( p2p_history_p2p_test graphene_chain ${PLATFORM_SPECIFIC_LIBS} )

add_test( NAME cse_vectors COMMAND cse_vectors_test )
add_test( NAME state_mmr COMMAND state_mmr_test )
add_test( NAME snapshot_format COMMAND snapshot_format_test )
add_test( NAME anchor COMMAND anchor_test )
add_test( NAME stark_backend COMMAND stark_backend_test )
add_test( NAME sync_protocol COMMAND sync_protocol_test )
add_test( NAME seed_pruning COMMAND seed_pruning_test )
add_test( NAME api_pruning COMMAND api_pruning_test )
add_test( NAME rolling_pruning COMMAND rolling_pruning_test )
add_test( NAME p2p_history_packaging COMMAND p2p_history_packaging_test )
add_test( NAME p2p_history_manifest COMMAND p2p_history_manifest_test )
add_test( NAME p2p_history_compression COMMAND p2p_history_compression_test )
add_test( NAME p2p_history_p2p COMMAND p2p_history_p2p_test )

add_subdirectory( generate_empty_blocks )
