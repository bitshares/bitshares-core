/**
 * BTS-KA-1 WP-K2 — key_transfer / key_claim / key_account_create operation tests
 *
 * Tests the three BTS-KA-1 operations (BSIP-154):
 *   - key_transfer_operation (op 81): serialize round-trip, validate, fee
 *   - key_claim_operation (op 82): serialize round-trip, validate, zero fee
 *   - key_account_create_operation (op 83): serialize round-trip, validate, fee
 */

#include <boost/test/unit_test.hpp>

#include <graphene/protocol/authority.hpp>
#include <graphene/protocol/operations.hpp>
#include <graphene/protocol/pq_authorization.hpp>
#include <graphene/protocol/pq_key.hpp>
#include <graphene/protocol/transaction.hpp>
#include <graphene/protocol/types.hpp>

#include <fc/io/pq_format.hpp>
#include <fc/crypto/mlkem.hpp>
#include <fc/crypto/mldsa.hpp>
#include <fc/crypto/sha256.hpp>

#include <array>
#include <cstring>
#include <functional>
#include <vector>

using namespace graphene::protocol;

BOOST_AUTO_TEST_SUITE( ka_operation_tests )

// Helper: pack/unpack in current PQ format so PQ-gated fields serialize
static key_transfer_operation roundtrip_kt( key_transfer_operation op )
{
   fc::raw::scoped_pq_format fmt( fc::raw::pq_format::current );
   auto packed = fc::raw::pack( op );
   return fc::raw::unpack<key_transfer_operation>( packed );
}

static key_claim_operation roundtrip_kc( key_claim_operation op )
{
   fc::raw::scoped_pq_format fmt( fc::raw::pq_format::current );
   auto packed = fc::raw::pack( op );
   return fc::raw::unpack<key_claim_operation>( packed );
}

static key_account_create_operation roundtrip_kac( key_account_create_operation op )
{
   fc::raw::scoped_pq_format fmt( fc::raw::pq_format::current );
   auto packed = fc::raw::pack( op );
   return fc::raw::unpack<key_account_create_operation>( packed );
}

//------------------------------------------------------------------------------
// Test: key_transfer operation serializes round-trip
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( key_transfer_roundtrip )
{
   try
   {
      key_transfer_operation op;
      op.fee = asset(100);
      op.from = account_id_type(1);
      op.amount = asset(5000);

      // 20-byte PQ key hash (all 0x42)
      std::array<unsigned char, 20> hash_data{};
      hash_data.fill( 0x42 );
      op.to_key_hash = pq_key_hash_type{ hash_data };

      auto unpacked = roundtrip_kt( op );

      BOOST_CHECK( unpacked.fee.amount == share_type(100) );
      BOOST_CHECK( unpacked.from == account_id_type(1) );
      BOOST_CHECK( !unpacked.to_key_hash.is_null() );
      BOOST_CHECK_EQUAL_COLLECTIONS(
         unpacked.to_key_hash.data.begin(), unpacked.to_key_hash.data.end(),
         hash_data.begin(), hash_data.end() );
      BOOST_CHECK( unpacked.amount.amount == share_type(5000) );
      BOOST_CHECK( !op.memo.valid() ); // classical memo fields should be null
   }
   catch( const fc::exception& e )
   {
      edump( ( e.to_detail_string() ) );
      throw;
   }
}

//------------------------------------------------------------------------------
// Test: key_transfer validate() rejects null key hash
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( key_transfer_validate_rejects_null_hash )
{
   try
   {
      key_transfer_operation op;
      op.fee = asset(100);
      op.from = account_id_type(1);
      op.amount = asset(5000);
      // to_key_hash is default-constructed (all zeros = null)

      BOOST_CHECK_THROW( op.validate(), fc::exception );
   }
   catch( const fc::exception& e )
   {
      edump( ( e.to_detail_string() ) );
      throw;
   }
}

//------------------------------------------------------------------------------
// Test: key_transfer validate() rejects zero amount
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( key_transfer_validate_rejects_zero_amount )
{
   try
   {
      key_transfer_operation op;
      op.fee = asset(100);
      op.from = account_id_type(1);
      op.amount = asset(0);

      std::array<unsigned char, 20> hash_data{};
      hash_data.fill( 0x42 );
      op.to_key_hash = pq_key_hash_type{ hash_data };

      BOOST_CHECK_THROW( op.validate(), fc::exception );
   }
   catch( const fc::exception& e )
   {
      edump( ( e.to_detail_string() ) );
      throw;
   }
}

//------------------------------------------------------------------------------
// Test: key_claim operation serializes round-trip
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( key_claim_roundtrip )
{
   try
   {
      key_claim_operation op;
      op.fee = asset(0);
      op.deposit_to_account = account_id_type(5);

      // Raw ML-DSA-87 public key (2592 bytes of 0x42)
      std::vector<char> mldsa_data( fc::ML_DSA_87_PUBLIC_KEY_SIZE, 0x42 );
      op.balance_owner_key = pq_public_key_type( 0, mldsa_data );

      key_balance_id_type bid( 1 );
      op.balances_to_claim.push_back( bid );

      auto unpacked = roundtrip_kc( op );

      BOOST_CHECK( unpacked.fee.amount == share_type(0) );
      BOOST_CHECK( unpacked.deposit_to_account == account_id_type(5) );
      BOOST_CHECK_EQUAL( unpacked.balances_to_claim.size(), 1 );
      BOOST_CHECK( unpacked.balances_to_claim[0] == bid );
   }
   catch( const fc::exception& e )
   {
      edump( ( e.to_detail_string() ) );
      throw;
   }
}

//------------------------------------------------------------------------------
// Test: key_claim validate() rejects empty balances_to_claim
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( key_claim_validate_rejects_empty )
{
   try
   {
      key_claim_operation op;
      op.fee = asset(0);
      op.deposit_to_account = account_id_type(5);
      // balances_to_claim is empty

      BOOST_CHECK_THROW( op.validate(), fc::exception );
   }
   catch( const fc::exception& e )
   {
      edump( ( e.to_detail_string() ) );
      throw;
   }
}

//------------------------------------------------------------------------------
// Test: key_claim validate() rejects duplicate balance ids
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( key_claim_validate_rejects_duplicates )
{
   try
   {
      key_claim_operation op;
      op.fee = asset(0);
      op.deposit_to_account = account_id_type(5);

      key_balance_id_type bid( 1 );
      op.balances_to_claim.push_back( bid );
      op.balances_to_claim.push_back( bid ); // duplicate

      BOOST_CHECK_THROW( op.validate(), fc::exception );
   }
   catch( const fc::exception& e )
   {
      edump( ( e.to_detail_string() ) );
      throw;
   }
}

//------------------------------------------------------------------------------
// Test: key_account_create operation serializes round-trip
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( key_account_create_roundtrip )
{
   try
   {
      key_account_create_operation op;
      op.fee = asset(1000);
      op.name = "alice";

      // Raw ML-DSA-87 public key
      std::vector<char> mldsa_data( fc::ML_DSA_87_PUBLIC_KEY_SIZE, 0x42 );
      op.key = pq_public_key_type( 0, mldsa_data );

      auto unpacked = roundtrip_kac( op );

      BOOST_CHECK( unpacked.fee.amount == share_type(1000) );
      BOOST_CHECK_EQUAL( unpacked.name, "alice" );
      BOOST_CHECK_EQUAL_COLLECTIONS(
         unpacked.key.data().begin(), unpacked.key.data().end(),
         mldsa_data.begin(), mldsa_data.end() );
      BOOST_CHECK( !unpacked.fee_paying_account.valid() );
   }
   catch( const fc::exception& e )
   {
      edump( ( e.to_detail_string() ) );
      throw;
   }
}

//------------------------------------------------------------------------------
// Test: key_account_create validate() rejects empty name
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( key_account_create_validate_rejects_empty_name )
{
   try
   {
      key_account_create_operation op;
      op.fee = asset(1000);
      op.name = "";

      std::vector<char> mldsa_data( fc::ML_DSA_87_PUBLIC_KEY_SIZE, 0x42 );
      op.key = pq_public_key_type( 0, mldsa_data );

      BOOST_CHECK_THROW( op.validate(), fc::exception );
   }
   catch( const fc::exception& e )
   {
      edump( ( e.to_detail_string() ) );
      throw;
   }
}

//------------------------------------------------------------------------------
// Test: key_claim fee is zero
//------------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE( key_claim_fee_is_zero )
{
   try
   {
      key_claim_operation op;
      op.fee = asset(0);
      op.deposit_to_account = account_id_type(5);

      std::vector<char> mldsa_data( fc::ML_DSA_87_PUBLIC_KEY_SIZE, 0x42 );
      op.balance_owner_key = pq_public_key_type( 0, mldsa_data );

      key_balance_id_type bid( 1 );
      op.balances_to_claim.push_back( bid );

      share_type fee = op.calculate_fee( key_claim_operation::fee_params_t() );
      BOOST_CHECK( fee == share_type(0) );
   }
   catch( const fc::exception& e )
   {
      edump( ( e.to_detail_string() ) );
      throw;
   }
}

//------------------------------------------------------------------------------
// RK-2: raw-PQ-key authority acceptance. key_claim_operation::get_required_authorities
// produces an authority(1, balance_owner_key, 1) entry; verify_authority must
// accept it with a valid ML-DSA-87 signature over the BSIP-147 per-key message
// and reject the transaction without one.
//------------------------------------------------------------------------------

namespace {

static const chain_id_type rk2_chain_id = fc::sha256::hash( std::string( "rk2-key-claim-authority" ) );

fc::mldsa87_private_key rk2_make_private_key( const std::string& seed )
{
   fc::sha256 seed_hash = fc::sha256::hash( seed );
   std::array<unsigned char, 32> seed_arr;
   std::memcpy( seed_arr.data(), seed_hash.data(), 32 );
   return fc::mldsa87_private_key::from_seed( seed_arr );
}

pq_public_key_type rk2_make_pq_key( const fc::mldsa87_private_key& sk )
{
   fc::mldsa87_public_key pk = sk.public_key();
   std::vector<char> key_data = pk.data();
   return pq_public_key_type( 0, key_data ); // tag 0 = ML-DSA-87
}

// BSIP-147 per-key message: SHA-256(pq_leg_digest(chain_id) || key_id),
// mirroring the construction in transaction.cpp check_authority().
fc::sha256 rk2_per_key_message( const signed_transaction& trx, const pq_public_key_type& key )
{
   fc::sha256::encoder enc;
   fc::raw::pack( enc, trx.pq_leg_digest( rk2_chain_id ) );
   fc::raw::pack( enc, key.key_id() );
   return enc.result();
}

std::vector<char> rk2_sign_pq_leg( const fc::mldsa87_private_key& sk,
                                    const signed_transaction& trx,
                                    const pq_public_key_type& key )
{
   fc::sha256 digest = rk2_per_key_message( trx, key );
   std::vector<char> msg( digest.data(), digest.data() + digest.data_size() );
   return sk.sign( msg );
}

void rk2_verify_authority( const signed_transaction& trx,
                           const std::function<const authority*(account_id_type)>& get_active,
                           const std::function<const authority*(account_id_type)>& get_owner,
                           const pq_signature_store* store )
{
   custom_authority_lookup get_custom =
      []( account_id_type, const operation&, rejected_predicate_map* )
      { return std::vector<authority>(); };
   trx.verify_authority( rk2_chain_id, get_active, get_owner, get_custom,
                         false, false, GRAPHENE_MAX_SIG_CHECK_DEPTH, store );
}

} // namespace

BOOST_AUTO_TEST_CASE( key_claim_get_required_authorities_has_pq_key_auth )
{
   auto sk = rk2_make_private_key( "rk2-get-required-seed" );
   auto pq_key = rk2_make_pq_key( sk );

   key_claim_operation op;
   op.fee = asset( 0 );
   op.deposit_to_account = account_id_type( 5 );
   op.balance_owner_key = pq_key;
   key_balance_id_type bid( 1 );
   op.balances_to_claim.push_back( bid );

   vector<authority> other;
   op.get_required_authorities( other );

   BOOST_CHECK_EQUAL( other.size(), 1u );
   BOOST_CHECK_EQUAL( other[0].weight_threshold, 1u );
   BOOST_CHECK_EQUAL( other[0].pq_key_auths.value.size(), 1u );
   BOOST_CHECK( other[0].pq_key_auths.value.find( pq_key ) != other[0].pq_key_auths.value.end() );
   BOOST_CHECK_EQUAL( other[0].pq_key_auths.value[ pq_key ], 1 );
}

BOOST_AUTO_TEST_CASE( key_claim_raw_pq_key_authority_accepted )
{
   auto sk = rk2_make_private_key( "rk2-key-claim-pq-seed" );
   auto pq_key = rk2_make_pq_key( sk );

   // Classical key for the deposit_to_account's active authority.
   fc::ecc::private_key class_sk = fc::ecc::private_key::generate();
   public_key_type class_pk = class_sk.get_public_key();

   authority deposit_auth;
   deposit_auth.set_weight_threshold( 1 );
   deposit_auth.key_auths[ class_pk ] = 1;

   key_claim_operation op;
   op.fee = asset( 0 );
   op.deposit_to_account = account_id_type( 5 );
   op.balance_owner_key = pq_key;
   key_balance_id_type bid( 1 );
   op.balances_to_claim.push_back( bid );

   signed_transaction trx;
   trx.operations.push_back( op );

   // The operation must publish the raw PQ key authority via get_required_authorities.
   vector<authority> other;
   op.get_required_authorities( other );
   BOOST_REQUIRE_EQUAL( other.size(), 1u );
   BOOST_REQUIRE_EQUAL( other[0].pq_key_auths.value.size(), 1u );
   BOOST_REQUIRE( other[0].pq_key_auths.value.find( pq_key ) != other[0].pq_key_auths.value.end() );

   // PQ signature alone authorizes — deposit_to_account not required to sign
   // (fee_payer() returns deposit_to_account but get_required_active_authorities erases it).
   // PQ signature over the per-key message for balance_owner_key.
   pq_signature_store store;
   store.add( pq_signature_type( 0, pq_key.key_id(), rk2_sign_pq_leg( sk, trx, pq_key ) ) );

   auto get_active = [&deposit_auth]( account_id_type ) -> const authority* { return &deposit_auth; };
   auto get_owner = get_active;

   BOOST_CHECK_NO_THROW( rk2_verify_authority( trx, get_active, get_owner, &store ) );
}

BOOST_AUTO_TEST_CASE( key_claim_raw_pq_key_authority_rejected_without_pq_sig )
{
   auto sk = rk2_make_private_key( "rk2-key-claim-pq-seed-2" );
   auto pq_key = rk2_make_pq_key( sk );

   fc::ecc::private_key class_sk = fc::ecc::private_key::generate();
   public_key_type class_pk = class_sk.get_public_key();

   authority deposit_auth;
   deposit_auth.set_weight_threshold( 1 );
   deposit_auth.key_auths[ class_pk ] = 1;

   key_claim_operation op;
   op.fee = asset( 0 );
   op.deposit_to_account = account_id_type( 5 );
   op.balance_owner_key = pq_key;
   key_balance_id_type bid( 1 );
   op.balances_to_claim.push_back( bid );

   signed_transaction trx;
   trx.operations.push_back( op );

   // No PQ signature and no classical signature for deposit_to_account
   // (fee_payer() returns deposit_to_account but get_required_active_authorities erases it).
   // The raw PQ key authority cannot be satisfied without a PQ signature,
   // so verify_authority must reject.
   pq_signature_store empty_store;

   auto get_active = [&deposit_auth]( account_id_type ) -> const authority* { return &deposit_auth; };
   auto get_owner = get_active;

   BOOST_CHECK_THROW( rk2_verify_authority( trx, get_active, get_owner, &empty_store ), fc::exception );
}

BOOST_AUTO_TEST_CASE( key_claim_raw_pq_key_authority_rejected_with_wrong_pq_key )
{
   // PQ signature from a different key than the one the operation declares.
   auto sk_declared = rk2_make_private_key( "rk2-declared-key-seed" );
   auto pq_key_declared = rk2_make_pq_key( sk_declared );

   auto sk_attacker = rk2_make_private_key( "rk2-attacker-key-seed" );
   auto pq_key_attacker = rk2_make_pq_key( sk_attacker );

   fc::ecc::private_key class_sk = fc::ecc::private_key::generate();
   public_key_type class_pk = class_sk.get_public_key();

   authority deposit_auth;
   deposit_auth.set_weight_threshold( 1 );
   deposit_auth.key_auths[ class_pk ] = 1;

   key_claim_operation op;
   op.fee = asset( 0 );
   op.deposit_to_account = account_id_type( 5 );
   op.balance_owner_key = pq_key_declared;
   key_balance_id_type bid( 1 );
   op.balances_to_claim.push_back( bid );

   signed_transaction trx;
   trx.operations.push_back( op );

   // No classical signature for deposit_to_account (fee_payer() returns it but
   // get_required_active_authorities erases it). The attacker's PQ signature
   // does not verify under the declared key, so verify_authority must reject.
   pq_signature_store store;
   fc::sha256 declared_key_msg = rk2_per_key_message( trx, pq_key_declared );
   std::vector<char> msg( declared_key_msg.data(), declared_key_msg.data() + declared_key_msg.data_size() );
   std::vector<char> attacker_sig = sk_attacker.sign( msg );
   store.add( pq_signature_type( 0, pq_key_declared.key_id(), attacker_sig ) );

   auto get_active = [&deposit_auth]( account_id_type ) -> const authority* { return &deposit_auth; };
   auto get_owner = get_active;

   BOOST_CHECK_THROW( rk2_verify_authority( trx, get_active, get_owner, &store ), fc::exception );
}

BOOST_AUTO_TEST_SUITE_END()
