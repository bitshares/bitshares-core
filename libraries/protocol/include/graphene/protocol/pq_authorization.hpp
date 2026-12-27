#pragma once
#include <graphene/protocol/pq_signature.hpp>
#include <graphene/protocol/types.hpp>
#include <fc/crypto/mldsa.hpp>
#include <fc/crypto/pq_types.hpp>
#include <fc/crypto/sha256.hpp>
#include <fc/crypto/sha384.hpp>
#include <fc/exception/exception.hpp>
#include <cstdint>
#include <vector>
#include <set>
#include <string>
#include <array>

namespace graphene { namespace protocol {

//------------------------------------------------------------------------------
// BTS-PQ-1 Task 2.2: PQ Signature Store with Cheap Rejection
//
// A key-referenced PQ signature store that performs cheap rejection before
// expensive signature verification. Enforces count cap, byte cap, tag
// validity, exact length, and duplicate key_ref detection.
//
// Hybrid PQ-leg digest: SHA-384("BTS-PQ-HYBRID/v1" || chain_id || tx_digest ||
// classical_sig || key_id)
//------------------------------------------------------------------------------

// Exception types for PQ signature store rejections.
// These are declared outside graphene::protocol to avoid namespace
// resolution issues with FC_DECLARE_DERIVED_EXCEPTION.
FC_DECLARE_DERIVED_EXCEPTION(
   pq_signature_store_exception, fc::exception, 4050000 )
FC_DECLARE_DERIVED_EXCEPTION(
   pq_signature_size_mismatch, pq_signature_store_exception, 4050001 )
FC_DECLARE_DERIVED_EXCEPTION(
   pq_duplicate_key_reference, pq_signature_store_exception, 4050002 )
FC_DECLARE_DERIVED_EXCEPTION(
   pq_signature_invalid_tag, pq_signature_store_exception, 4050003 )
FC_DECLARE_DERIVED_EXCEPTION(
   pq_signature_count_exceeded, pq_signature_store_exception, 4050004 )
FC_DECLARE_DERIVED_EXCEPTION(
   pq_signature_budget_exceeded, pq_signature_store_exception, 4050005 )

} } // graphene::protocol

// Re-open namespace for the class definition
namespace graphene { namespace protocol {

//------------------------------------------------------------------------------
// pq_signature_store
//------------------------------------------------------------------------------
class pq_signature_store
{
   public:
      // Construction with budget limits. max_bytes == 0 means no byte budget
      // is enforced (unlimited, matching chain_parameters::get_maximum_signature_data_size).
      // max_count defaults to a derived value from chain_parameters::get_maximum_signature_count().
      // preverified optionally points at a transaction's GOV-21 token set filled by
      // parallel precompute; matching tokens skip the serial cryptographic verify.
      pq_signature_store( uint32_t max_count = 10000,
                          uint64_t max_bytes = 1000000,
                          uint32_t disabled_pq_schemes = 0,
                          const std::set<fc::sha256>* preverified = nullptr );

      // Add a PQ signature envelope to the store. Performs cheap rejection
      // checks before accepting: tag validity, exact length, count cap,
      // byte cap, duplicate key_ref.
      void add( const pq_signature_type& sig );

      // Number of signatures in the store.
      uint32_t size() const;

      // Total bytes of all signature payloads (tag + key_ref + sig).
      uint64_t total_bytes() const;

      // Set of key references in the store.
      const std::set<fc::sha256>& key_refs() const;

      // All signatures in the store.
      const std::vector<pq_signature_type>& signatures() const;

      // Compute hybrid PQ-leg digest: SHA-384("BTS-PQ-HYBRID/v1" ||
      // chain_id || tx_digest || classical_sig || key_id)
      static std::array<unsigned char, 48> hybrid_leg_digest(
         const fc::sha256& chain_id,
         const fc::sha256& tx_digest,
         const std::vector<char>& classical_sig,
         const fc::sha256& key_ref );

      // Check if a key_ref is already in the store.
      bool has_key_ref( const fc::sha256& key_ref ) const;

      // Find a signature by key_ref. Returns nullptr if not found.
      const pq_signature_type* find_signature( const fc::sha256& key_ref ) const;

      // Validate exact signature length for the given tag.
      // GOV-14: constexpr and public so it can be used in static_asserts to
      // verify the codec registry size table matches the pq_authorization table.
      static constexpr uint32_t expected_sig_size( uint8_t tag )
      {
         switch ( tag )
         {
            case 0: return fc::ML_DSA_87_SIGNATURE_SIZE;   // ML-DSA-87
            case 1: return 0;     // ML-DSA-65: reserved, never accepted
            case 2: return 0;     // SLH-DSA: variable size
            case 3: return fc::HYBRID_SIGNATURE_SIZE;      // Hybrid
            case fc::raw::PQ_SIGNATURE_ABSENT_TAG: return 0;        // absent signature
            default: return 0;    // invalid tag
         }
      }

      // GOV-21: report whether @p token was produced by parallel precompute,
      // counting hits for diagnostics/tests.
      bool was_preverified( const fc::sha256& token ) const;

      // Number of verification steps skipped because of a precomputed token.
      uint32_t preverified_hits() const { return _preverified_hits; }

   private:
      uint32_t _max_count;
      uint64_t _max_bytes;
      uint64_t _total_bytes;
      uint32_t _disabled_pq_schemes;
      std::vector<pq_signature_type> _sigs;
      std::set<fc::sha256> _key_refs;
      const std::set<fc::sha256>* _preverified;
      mutable uint32_t _preverified_hits;
};

//------------------------------------------------------------------------------
// Inline implementations
//------------------------------------------------------------------------------

inline uint32_t pq_signature_store::size() const
{
   return static_cast<uint32_t>( _sigs.size() );
}

inline uint64_t pq_signature_store::total_bytes() const
{
   return _total_bytes;
}

inline const std::set<fc::sha256>& pq_signature_store::key_refs() const
{
   return _key_refs;
}

inline const std::vector<pq_signature_type>& pq_signature_store::signatures() const
{
   return _sigs;
}

inline bool pq_signature_store::has_key_ref( const fc::sha256& key_ref ) const
{
   return _key_refs.find( key_ref ) != _key_refs.end();
}

inline const pq_signature_type* pq_signature_store::find_signature( const fc::sha256& key_ref ) const
{
   for( const auto& sig : _sigs )
   {
      if( sig.key_ref() == key_ref )
         return &sig;
   }
   return nullptr;
}

} } // graphene::protocol
