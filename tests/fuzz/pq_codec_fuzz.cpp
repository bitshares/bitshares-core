/**
 * libFuzzer target for PQ codec unpack/decoders (BTS-PQ-1, R8-AD-10 / PQ-10).
 *
 * Feeds arbitrary bytes to every PQ wire-format unpack overload and verifies
 * that malformed input is handled gracefully: no crash, no OOM, no uncaught
 * exception, no allocation blow-up.
 *
 * The host process runs this target under ASan + UBSan. A crash, timeout, or
 * allocation above the cap fails the fuzzing job (see .github/workflows/fuzz.yml).
 *
 * Coverage targets:
 *   fc level      -- mldsa87_public_key/signature, mlkem_*_key, slhdsa_public_key,
 *                    hybrid_signature
 *   protocol level -- pq_public_key_type, pq_signature_type (attacker-reachable
 *                    wire entry points that parse tag + exact-length payloads)
 *
 * Build with -DFC_PQ_FUZZ_TESTS=ON under Clang (see tests/CMakeLists.txt).
 */

#include <fc/crypto/mldsa.hpp>
#include <fc/crypto/mlkem.hpp>
#include <fc/crypto/slhdsa.hpp>
#include <fc/crypto/pq_types.hpp>
#include <fc/io/raw.hpp>

#include <graphene/protocol/types.hpp>
#include <graphene/protocol/pq_key.hpp>
#include <graphene/protocol/pq_signature.hpp>

#include <cstddef>
#include <cstdint>

namespace {

// The largest single allocation any decoder may request from fuzz input.
// A packet larger than this is rejected before unpacking.
constexpr size_t MAX_FUZZ_INPUT = 100000;

// Run one unpack overload. Any exception is an expected outcome (malformed
// input), not a failure. The only failure is a crash or sanitizer trip.
template<typename T>
void try_unpack( const uint8_t* data, size_t size )
{
   try
   {
      fc::datastream<const char*> ds( reinterpret_cast<const char*>( data ), size );
      T obj{};
      fc::raw::unpack( ds, obj );
   }
   catch( ... )
   {
      // Malformed input is allowed to throw. Swallow and continue so the
      // next decoder also sees the same bytes.
   }
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput( const uint8_t* data, size_t size )
{
   if( size > MAX_FUZZ_INPUT )
      return 0;

   // ---- fc-level fixed-size types -------------------------------------
   try_unpack<fc::mldsa87_public_key>( data, size );      // 2592 B
   try_unpack<fc::mldsa87_signature>( data, size );        // 4627 B
   try_unpack<fc::mlkem_encapsulation_key>( data, size );  // 1568 B
   try_unpack<fc::mlkem_decapsulation_key>( data, size );  // 3168 B
   try_unpack<fc::slhdsa_public_key>( data, size );        // 33 / 65 B
   try_unpack<fc::hybrid_signature>( data, size );         // 4692 B

   // ---- protocol-level tag-gated wire types ---------------------------
   // These are the byte-parsing entry points reached from the P2P layer,
   // so they matter most for remote-attacker fuzzing.
   try_unpack<graphene::protocol::pq_public_key_type>( data, size );
   try_unpack<graphene::protocol::pq_signature_type>( data, size );

   return 0;
}
