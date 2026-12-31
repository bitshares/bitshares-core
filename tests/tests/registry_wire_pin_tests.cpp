#include <boost/test/unit_test.hpp>
#include <graphene/protocol/operations.hpp>

using namespace graphene::protocol;

BOOST_AUTO_TEST_SUITE( registry_wire_pin_tests )

BOOST_AUTO_TEST_CASE( f_tags_are_118_to_125 )
{
   BOOST_CHECK_EQUAL( (int)operation::tag<oracle_foreign_publish_operation>::value, 118 );
   BOOST_CHECK_EQUAL( (int)operation::tag<accs_declare_gateway_operation>::value, 119 );
   BOOST_CHECK_EQUAL( (int)operation::tag<accs_deactivate_gateway_operation>::value, 120 );
   BOOST_CHECK_EQUAL( (int)operation::tag<accs_create_offer_operation>::value, 121 );
   BOOST_CHECK_EQUAL( (int)operation::tag<accs_cancel_offer_operation>::value, 122 );
   BOOST_CHECK_EQUAL( (int)operation::tag<accs_match_offer_operation>::value, 123 );
   BOOST_CHECK_EQUAL( (int)operation::tag<accs_fulfill_operation>::value, 124 );
   BOOST_CHECK_EQUAL( (int)operation::tag<accs_claim_griefing_operation>::value, 125 );
}

BOOST_AUTO_TEST_SUITE_END()
