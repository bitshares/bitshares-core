/**
 * libFuzzer target for HF visitor operation round-trip (BTS-PQ-1, HF-05).
 *
 * Validates that all 80 operation tags (0–79) round-trip correctly under
 * both pq_format::legacy and pq_format::current. Uses FC reflection to
 * enumerate tags and construct operations via default constructors.
 *
 * Build with -DFC_PQ_FUZZ_TESTS=ON under Clang (see tests/CMakeLists.txt).
 */

#include <boost/test/unit_test.hpp>

#include <fc/io/raw.hpp>
#include <fc/reflect/variant.hpp>

#include <graphene/protocol/operations.hpp>

#include <cstddef>
#include <cstdint>
#include <vector>

namespace {

// Maximum input size for the fuzzer (we don't actually use the input bytes
// for this fuzzer; we use it as a seed to vary operation construction).
constexpr size_t MAX_FUZZ_INPUT = 1024;

// Run round-trip test for a single operation tag under a specific PQ format.
template<typename Operation>
bool test_tag_roundtrip( size_t tag, fc::raw::pq_format fmt )
{
   try
   {
      // Create operation instance via default construction
      graphene::protocol::operation op;
      op.set_which( tag );

      // Pack under the specified PQ format
      {
         fc::raw::scoped_pq_format scope( fmt );
         std::vector<char> packed = fc::raw::pack( op );

         // Unpack into a fresh operation
         fc::datastream<const char*> ds( packed.data(), packed.size() );
         graphene::protocol::operation unpacked;
         fc::raw::unpack( ds, unpacked );

         // Assert tag matches
         if( unpacked.which() != tag )
            return false;

         // Re-pack and assert byte-for-byte equality
         std::vector<char> repacked = fc::raw::pack( unpacked );
         if( repacked != packed )
            return false;
      }
      return true;
   }
   catch( ... )
   {
      // Any exception during pack/unpack is a failure
      return false;
   }
}

// Test a single tag under both PQ formats
bool test_tag_all_formats( size_t tag )
{
   // Test legacy format
   if( !test_tag_roundtrip<graphene::protocol::operation>( tag, fc::raw::pq_format::legacy ) )
      return false;

   // Test current (PQ) format
   if( !test_tag_roundtrip<graphene::protocol::operation>( tag, fc::raw::pq_format::current ) )
      return false;

   return true;
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput( const uint8_t* data, size_t size )
{
   if( size > MAX_FUZZ_INPUT )
      return 0;

   // Use first byte as seed to vary which tag we test
   graphene::protocol::operation dummy_op;
   size_t tag = (size > 0) ? (data[0] % dummy_op.count()) : 0;

   // Test the selected tag under both PQ formats
   if( !test_tag_all_formats( tag ) )
   {
      // Force a crash for libFuzzer to report
      __builtin_trap();
   }

   return 0;
}