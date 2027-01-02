add_executable( state_hash_tool main.cpp )
target_link_libraries( state_hash_tool PRIVATE graphene_chain graphene_protocol fc )

install( TARGETS state_hash_tool
         RUNTIME DESTINATION bin )
