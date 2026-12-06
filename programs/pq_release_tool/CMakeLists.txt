add_executable( pq_release_tool main.cpp )

target_link_libraries( pq_release_tool
                       PRIVATE graphene_app graphene_chain graphene_egenesis_none graphene_protocol fc ${CMAKE_DL_LIBS} ${PLATFORM_SPECIFIC_LIBS} )

install( TARGETS
   pq_release_tool

   RUNTIME DESTINATION bin
   LIBRARY DESTINATION lib
   ARCHIVE DESTINATION lib
)
