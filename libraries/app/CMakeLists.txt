file(GLOB HEADERS "include/graphene/app/*.hpp")
file(GLOB EGENESIS_HEADERS "../egenesis/include/graphene/app/*.hpp")

add_library( graphene_app 
             api.cpp
             api_objects.cpp
             application.cpp
             util.cpp
             database_api.cpp
             plugin.cpp
             config_util.cpp
             pq_release.cpp
             ${HEADERS}
             ${EGENESIS_HEADERS}
           )

# need to link graphene_debug_witness because plugins aren't sufficiently isolated #246
target_link_libraries( graphene_app
                       graphene_market_history graphene_account_history graphene_elasticsearch graphene_grouped_orders
                       graphene_api_helper_indexes graphene_custom_operations graphene_debug_witness
                       graphene_chain graphene_net graphene_utilities fc )
target_include_directories( graphene_app
                            PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include"
                            "${CMAKE_CURRENT_SOURCE_DIR}/../egenesis/include" )

# BSIP PQ-C section 6: release keys and signed release checkpoints, compiled in
file( READ "${CMAKE_CURRENT_SOURCE_DIR}/pq_release/release_keys.json" GRAPHENE_PQ_RELEASE_KEYS_JSON )
file( READ "${CMAKE_CURRENT_SOURCE_DIR}/pq_release/checkpoints.json" GRAPHENE_PQ_RELEASE_CHECKPOINTS_JSON )
configure_file( "${CMAKE_CURRENT_SOURCE_DIR}/pq_release_data.hpp.in"
                "${CMAKE_CURRENT_BINARY_DIR}/include/graphene/app/pq_release_data.hpp" @ONLY )
set_property( DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
              "${CMAKE_CURRENT_SOURCE_DIR}/pq_release/release_keys.json"
              "${CMAKE_CURRENT_SOURCE_DIR}/pq_release/checkpoints.json"
              "${CMAKE_CURRENT_SOURCE_DIR}/pq_release_data.hpp.in" )
target_include_directories( graphene_app PUBLIC "${CMAKE_CURRENT_BINARY_DIR}/include" )

if(MSVC)
  set_source_files_properties( application.cpp api.cpp database_api.cpp PROPERTIES COMPILE_FLAGS "/bigobj" )
endif(MSVC)

INSTALL( TARGETS
   graphene_app

   RUNTIME DESTINATION bin
   LIBRARY DESTINATION lib
   ARCHIVE DESTINATION lib
)
INSTALL( FILES ${HEADERS} DESTINATION "include/graphene/app" )
