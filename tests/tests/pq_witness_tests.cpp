// Helper: mutate state by creating a new account (creates new objects in DB)
static void mutate_state( database_fixture& fixture )
{
   static int counter = 0;
   std::string name = "test_account_" + std::to_string(++counter);
   auto new_key = fixture.generate_private_key( "test_key" ).get_public_key();
   fixture.create_account( name, new_key );
}
