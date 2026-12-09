#include <graphene/protocol/pq_authorization.hpp>
#include <fc/crypto/sha256.hpp>

namespace graphene { namespace protocol {

FC_IMPLEMENT_DERIVED_EXCEPTION(
   pq_signature_count_exceeded, pq_signature_store_exception, 4050004,
   "PQ signature store count cap exceeded" )
FC_IMPLEMENT_DERIVED_EXCEPTION(
   pq_signature_duplicate_key_ref, pq_signature_store_exception, 4050002,
   "Duplicate PQ key reference in signature store" )
FC_IMPLEMENT_DERIVED_EXCEPTION(
   pq_signature_byte_budget_exceeded, pq_signature_store_exception, 4050005,
   "PQ signature store byte budget exceeded" )
FC_IMPLEMENT_DERIVED_EXCEPTION(
   pq_signature_invalid_tag, pq_signature_store_exception, 4050003,
   "PQ signature tag is not supported" )
FC_IMPLEMENT_DERIVED_EXCEPTION(
   pq_signature_over_length, pq_signature_store_exception, 4050001,
   "PQ signature exceeds expected length" )
FC_IMPLEMENT_DERIVED_EXCEPTION(
   pq_signature_store_exception, fc::exception, 4050000,
   "PQ signature store exception" )

//------------------------------------------------------------------------------
// pq_signature_store
//------------------------------------------------------------------------------

pq_signature_store::pq_signature_store( uint32_t max_count, uint64_t max_bytes )
   : _max_count( max_count ), _max_bytes( max_bytes ), _total_bytes( 0 )
{}

uint32_t pq_signature_store::expected_sig_size( uint8_t tag )
{
   switch ( tag )
   {
      case 0: return 4627;  // ML-DSA-87
      case 1: return 3309;  // ML-DSA-65 (reserved)
      case 2: return 7856;  // SLH-DSA 128s
      case 3: return 4692;  // Hybrid [65][4627]
      default: return 0;    // invalid tag
   }
}

void pq_signature_store::add( const pq_signature_type& sig )
{
   // Tag validity check.
   uint32_t expected_size = expected_sig_size( sig.which() );
   if ( expected_size == 0 )
      FC_THROW_EXCEPTION( pq_signature_invalid_tag,
                          "PQ signature tag ${t} is not supported", ("t", sig.which()) );

   // Exact length check.
   if ( sig.sig().size() != expected_size )
      FC_THROW_EXCEPTION( pq_signature_over_length,
                          "PQ signature tag ${t} expects ${e} bytes, got ${a}",
                          ("t", sig.which())("e", expected_size)("a", sig.sig().size()) );

   // Duplicate key_ref check.
   if ( _key_refs.find( sig.key_ref() ) != _key_refs.end() )
      FC_THROW_EXCEPTION( pq_signature_duplicate_key_ref,
                          "Duplicate PQ key reference in signature store" );

   // Count cap check.
   if ( _sigs.size() >= _max_count )
      FC_THROW_EXCEPTION( pq_signature_count_exceeded,
                          "PQ signature store count cap ${c} exceeded", ("c", _max_count) );

   // Byte cap check.
   uint64_t sig_bytes = 1 + 32 + sig.sig().size();  // tag + key_ref + sig
   if ( _total_bytes + sig_bytes > _max_bytes )
      FC_THROW_EXCEPTION( pq_signature_byte_budget_exceeded,
                          "PQ signature store byte budget ${b} exceeded", ("b", _max_bytes) );

   // All checks passed; add the signature.
   _sigs.push_back( sig );
   _key_refs.insert( sig.key_ref() );
   _total_bytes += sig_bytes;
}

fc::sha256 pq_signature_store::hybrid_leg_digest(
   const fc::sha256& chain_id,
   const fc::sha256& tx_digest,
   const std::vector<char>& classical_sig,
   const fc::sha256& key_ref )
{
   // SHA-256("BTS-PQ-HYBRID/v1" || chain_id || tx_digest || classical_sig || key_id)
   fc::sha256::encoder enc;
   const char* domain = "BTS-PQ-HYBRID/v1";
   enc.write( domain, 16 );
   enc.write( (const char*)chain_id.data(), 32 );
   enc.write( (const char*)tx_digest.data(), 32 );
   enc.write( classical_sig.data(), classical_sig.size() );
   enc.write( (const char*)key_ref.data(), 32 );
   return enc.result();
}

} } // graphene::protocol
