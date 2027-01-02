/*
 * Merge plumbing — per-tree G1 tag position test (Task 2, X-09 per-tree).
 *
 * The final H2R+G1R union lays operations out as one consecutive block:
 * H1 ops at 78-85, G1 stealth ops at 86-90, G1 BSIP-158 sidepaths at 91-94.
 * This test pins the tag positions after the renumber.
 */
#include <boost/test/unit_test.hpp>

#include <graphene/protocol/operations.hpp>

using namespace graphene::protocol;

BOOST_AUTO_TEST_SUITE(merge_tag_order_tests)

BOOST_AUTO_TEST_CASE(tags_pq_78_to_85)
{
   const int tag78 = operation::tag<unblind_to_pq_account_operation>::value;
   const int tag79 = operation::tag<account_migrate_pq_operation>::value;
   const int tag80 = operation::tag<recovery_commitment_operation>::value;
   const int tag81 = operation::tag<key_transfer_operation>::value;
   const int tag82 = operation::tag<key_claim_operation>::value;
   const int tag83 = operation::tag<key_account_create_operation>::value;
   const int tag84 = operation::tag<attest_anchor_operation>::value;
   const int tag85 = operation::tag<dispute_anchor_operation>::value;
   BOOST_CHECK_EQUAL( tag78, 78 );
   BOOST_CHECK_EQUAL( tag79, 79 );
   BOOST_CHECK_EQUAL( tag80, 80 );
   BOOST_CHECK_EQUAL( tag81, 81 );
   BOOST_CHECK_EQUAL( tag82, 82 );
   BOOST_CHECK_EQUAL( tag83, 83 );
   BOOST_CHECK_EQUAL( tag84, 84 );
   BOOST_CHECK_EQUAL( tag85, 85 );
}

BOOST_AUTO_TEST_CASE(tags_stealth_86_to_90)
{
   const int tag86 = operation::tag<stealth_transfer_operation>::value;
   const int tag87 = operation::tag<freeze_blind_operation>::value;
   const int tag88 = operation::tag<turnstile_reproof_operation>::value;
   const int tag89 = operation::tag<parity_review_operation>::value;
   const int tag90 = operation::tag<stealth_explicit_spend_operation>::value;
   BOOST_CHECK_EQUAL( tag86, 86 );
   BOOST_CHECK_EQUAL( tag87, 87 );
   BOOST_CHECK_EQUAL( tag88, 88 );
   BOOST_CHECK_EQUAL( tag89, 89 );
   BOOST_CHECK_EQUAL( tag90, 90 );
}

BOOST_AUTO_TEST_CASE(tags_sidepaths_91_to_94)
{
   const int tag91 = operation::tag<key_to_key_transfer_operation>::value;
   const int tag92 = operation::tag<key_to_blind_transfer_operation>::value;
   const int tag93 = operation::tag<blind_to_key_transfer_operation>::value;
   const int tag94 = operation::tag<key_to_account_transfer_operation>::value;
   BOOST_CHECK_EQUAL( tag91, 91 );
   BOOST_CHECK_EQUAL( tag92, 92 );
   BOOST_CHECK_EQUAL( tag93, 93 );
   BOOST_CHECK_EQUAL( tag94, 94 );
}

BOOST_AUTO_TEST_SUITE_END()
