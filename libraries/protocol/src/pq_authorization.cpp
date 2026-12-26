#include <graphene/protocol/pq_authorization.hpp>
#include <fc/crypto/mldsa.hpp>
#include <fc/crypto/pq_types.hpp>
#include <fc/crypto/pq_verifier.hpp>
#include <fc/crypto/sha384.hpp>
#include <array>
#include <cstring>

namespace graphene { namespace protocol {

// GOV-14: Single source of truth for PQ signature sizes. These static_asserts
// guarantee the codec registry sizes (fc::ML_DSA_87_SIGNATURE_SIZE,
// fc::HYBRID_SIGNATURE_SIZE) match the values used by pq_signature_store and
// the consensus verify path in transaction.cpp, preventing silent
// acceptance/rejection failures from size-table drift.
static_assert( fc::ML_DSA_87_SIGNATURE_SIZE == 4627,
               "ML_DSA_87_SIGNATURE_SIZE must equal 4627 (ML-DSA-87 signature size)" );
static_assert( fc::HYBRID_SIGNATURE_SIZE == 4692,
               "HYBRID_SIGNATURE_SIZE must equal 4692 (hybrid signature size: 65 + 4627)" );

FC_IMPLEMENT_DERIVED_EXCEPTION(
   pq_signature_count_exceeded, pq_signature_store_exception, 4050004,
   "PQ signature store count cap exceeded" )
FC_IMPLEMENT_DERIVED_EXCEPTION(
   pq_duplicate_key_reference, pq_signature_store_exception, 4050002,
   "Duplicate PQ key reference in signature store" )
FC_IMPLEMENT_DERIVED_EXCEPTION(
   pq_signature_budget_exceeded, pq_signature_store_exception, 4050005,
   "PQ signature store byte budget exceeded" )
FC_IMPLEMENT_DERIVED_EXCEPTION(
   pq_signature_invalid_tag, pq_signature_store_exception, 4050003,
   "PQ signature tag is not supported" )
FC_IMPLEMENT_DERIVED_EXCEPTION(
   pq_signature_size_mismatch, pq_signature_store_exception, 4050001,
   "PQ signature exceeds expected length" )
FC_IMPLEMENT_DERIVED_EXCEPTION(
   pq_signature_store_exception, fc::exception, 4050000,
   "PQ signature store exception" )

//------------------------------------------------------------------------------
// pq_signature_store
//------------------------------------------------------------------------------

pq_signature_store::pq_signature_store( uint32_t max_count, uint64_t max_bytes,
                                         uint32_t disabled_pq_schemes,
                                         const std::set<fc::sha256>* preverified )
   : _max_count( max_count ), _max_bytes( max_bytes ), _total_bytes( 0 ),
     _disabled_pq_schemes( disabled_pq_schemes ), _preverified( preverified ),
     _preverified_hits( 0 )
{}

bool pq_signature_store::was_preverified( const fc::sha256& token ) const
{
   if( _preverified == nullptr )
      return false;
   if( _preverified->find( token ) == _preverified->end() )
      return false;
   ++_preverified_hits;
   return true;
}

constexpr uint32_t pq_signature_store::expected_sig_size( uint8_t tag )
{
   switch ( tag )
   {
      case 0: return fc::ML_DSA_87_SIGNATURE_SIZE;   // ML-DSA-87
      case 1: return 0;     // ML-DSA-65: reserved, never accepted (BTS-PQ-1 A3 F.3)
      case 2: return 0;     // SLH-DSA: variable (7856 for 128s, 29792 for 256s)
      case 3: return fc::HYBRID_SIGNATURE_SIZE;      // Hybrid [65][4627]
      case fc::raw::PQ_SIGNATURE_ABSENT_TAG: return 0;   // absent signature: no sig bytes
      default: return 0;    // invalid tag
   }
}

// GOV-14: Compile-time parity checks between the pq_authorization size table
// (expected_sig_size) and the fc codec constants. These catch any future drift
// where a codec size changes but expected_sig_size() is not updated,
// preventing silent acceptance/rejection of PQ signatures. The pq_codec_table
// in fc/crypto/pq_verifier.cpp has equivalent static_asserts comparing the
// codec table to the same fc constants.
static_assert( pq_signature_store::expected_sig_size( 0 ) == fc::ML_DSA_87_SIGNATURE_SIZE,
               "expected_sig_size(0) must equal fc::ML_DSA_87_SIGNATURE_SIZE" );
static_assert( pq_signature_store::expected_sig_size( 3 ) == fc::HYBRID_SIGNATURE_SIZE,
               "expected_sig_size(3) must equal fc::HYBRID_SIGNATURE_SIZE" );

void pq_signature_store::add( const pq_signature_type& sig )
{
   // Tag 1 (ML-DSA-65) is reserved. A3 F.3 marks it "Reserved, not
   // implemented, reject": no verifier exists, so the signature could never
   // earn weight, and accepting it would let a transaction carry an
   // unimplemented algorithm into a block.
   if ( sig.which() == 1 )
      FC_THROW_EXCEPTION( pq_signature_invalid_tag,
                          "PQ signature tag 1 (ML-DSA-65) is reserved and not implemented" );

    // Arena R3-CA-02: reject signatures whose tag is in the disabled set.
    // committee_member_update_global_parameters_evaluator sets disabled_pq_schemes
    // via chain parameters; any signature carrying a disabled tag must be
    // refused at the store boundary so no transaction can carry it into a block.
    if ( _disabled_pq_schemes & ( 1u << sig.which() ) )
       FC_THROW_EXCEPTION( pq_signature_invalid_tag,
                           "PQ signature tag ${t} is disabled by chain parameters",
                           ("t", sig.which()) );

   // Tag validity check. The absent-signature tag carries no sig bytes.
   uint32_t expected_size = expected_sig_size( sig.which() );
   if ( sig.which() != fc::raw::PQ_SIGNATURE_ABSENT_TAG &&
        expected_size == 0 && sig.which() > 3 )
      FC_THROW_EXCEPTION( pq_signature_invalid_tag,
                          "PQ signature tag ${t} is not supported", ("t", sig.which()) );

   // Exact length check. An absent signature carries no sig bytes.
   bool size_ok = ( sig.which() == fc::raw::PQ_SIGNATURE_ABSENT_TAG && sig.sig().empty() );
   if ( !size_ok && sig.which() == 2 )
   {
      // SLH-DSA: parameter-set byte || signature bytes
      if ( sig.sig().size() >= 1 )
      {
         unsigned char param_byte = static_cast<unsigned char>( sig.sig()[0] );
         switch ( param_byte )
         {
            case 0x03: size_ok = ( sig.sig().size() == 7856 ); break;  // SLH-DSA 128s
            case 0x07: size_ok = ( sig.sig().size() == 29792 ); break; // SLH-DSA 256s
            default: break;
         }
      }
   }
   else if ( expected_size != 0 )
   {
      size_ok = ( sig.sig().size() == expected_size );
   }

   if ( !size_ok )
      FC_THROW_EXCEPTION( pq_signature_size_mismatch,
                          "PQ signature tag ${t} has invalid size ${a}",
                          ("t", sig.which())("a", sig.sig().size()) );

   // Duplicate key_ref check.
   if ( _key_refs.find( sig.key_ref() ) != _key_refs.end() )
      FC_THROW_EXCEPTION( pq_duplicate_key_reference,
                          "Duplicate PQ key reference in signature store" );

   // Count cap check.
   if ( _sigs.size() >= _max_count )
      FC_THROW_EXCEPTION( pq_signature_count_exceeded,
                          "PQ signature store count cap ${c} exceeded", ("c", _max_count) );

   // Byte cap check. A zero budget means unlimited (no byte cap), matching
   // the documented semantics in validate() and chain_parameters.
   // An explicit non-zero budget limits total PQ signature bytes.
   uint64_t sig_bytes = 1 + 32 + sig.sig().size();  // tag + key_ref + sig
   if ( _max_bytes != 0 && _total_bytes + sig_bytes > _max_bytes )
      FC_THROW_EXCEPTION( pq_signature_budget_exceeded,
                          "PQ signature store byte budget ${b} exceeded", ("b", _max_bytes) );

   // All checks passed; add the signature.
   _sigs.push_back( sig );
   _key_refs.insert( sig.key_ref() );
   _total_bytes += sig_bytes;
}

std::array<unsigned char, 48> pq_signature_store::hybrid_leg_digest(
   const fc::sha256& chain_id,
   const fc::sha256& tx_digest,
   const std::vector<char>& classical_sig,
   const fc::sha256& key_ref )
{
   // SHA-384("BTS-PQ-HYBRID/v1" || chain_id || tx_digest || classical_sig || key_id)
   // BLOCKER-3: canonical hybrid PQ-leg digest binding the classical signature
   // bytes into the PQ digest, preventing cross-leg substitution attacks.
   static const char domain[] = "BTS-PQ-HYBRID/v1";
   fc::sha384::encoder e;
   e.write( domain, static_cast<uint32_t>( sizeof( domain ) - 1 ) );
   e.write( chain_id.data(), fc::sha256::data_size() );
   e.write( tx_digest.data(), fc::sha256::data_size() );
   e.write( classical_sig.data(), classical_sig.size() );
   e.write( key_ref.data(), fc::sha256::data_size() );
   auto h = e.result();
   std::array<unsigned char, 48> out{};
   std::memcpy( out.data(), h.data(), h.data_size() );
   return out;
}

} } // graphene::protocol
