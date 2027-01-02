#pragma once
#include <graphene/protocol/base.hpp>
#include <graphene/protocol/asset.hpp>
#include <graphene/protocol/authority.hpp>
#include <graphene/protocol/memo.hpp>
#include <graphene/protocol/pq_key.hpp>
#include <graphene/protocol/stealth.hpp>
#include <graphene/protocol/types.hpp>
#include <graphene/protocol/key_memo.hpp>

#include <fc/exception/exception.hpp>

#include <cstdint>
#include <string>
#include <vector>
#include <optional>
#include <array>

namespace graphene { namespace protocol {

struct key_to_key_transfer_operation : public base_operation
{
   struct fee_params_t {
      uint64_t fee = 5 * GRAPHENE_BLOCKCHAIN_PRECISION;
   };

   asset                 fee;
   pq_key_hash_type      from;
   pq_public_key_type    from_key;
   pq_key_hash_type      to;
   share_type            amount;
   uint64_t              from_nonce;
   vector<char>          signature;
   optional<key_memo_data> key_memo; // FS-1A: PQ memo; binding assert ties recipient_kem to `to`
   account_id_type fee_payer() const { return GRAPHENE_TEMP_ACCOUNT; }
   void validate() const;
   share_type calculate_fee(const fee_params_t&) const;
};

struct key_to_blind_transfer_operation : public base_operation
{
   struct fee_params_t {
      uint64_t fee              = 5 * GRAPHENE_BLOCKCHAIN_PRECISION;
      uint32_t price_per_output = 5 * GRAPHENE_BLOCKCHAIN_PRECISION;
   };
   asset                 fee;
   pq_key_hash_type      from;
   pq_public_key_type    from_key;
   asset                 amount;
   blind_factor_type     blinding_factor;
   vector<stealth_blind_output>   outputs;
   uint64_t                       from_nonce;
   vector<char>                   signature;
   optional<key_memo_data> key_memo; // FS-1A: PQ memo cover note + per-output memo on stealth_blind_output
   account_id_type fee_payer() const { return GRAPHENE_TEMP_ACCOUNT; }
   void validate() const;
   share_type calculate_fee(const fee_params_t&) const;
};

struct blind_to_key_transfer_operation : public base_operation
{
   struct fee_params_t {
      uint64_t fee              = 5 * GRAPHENE_BLOCKCHAIN_PRECISION;
      uint32_t price_per_input  = 5 * GRAPHENE_BLOCKCHAIN_PRECISION;
   };
   asset                 fee;
   vector<stealth_spend_input>    inputs;
   pq_public_key_type             to_key;
   pq_key_hash_type               to;
   share_type                     amount;
   blind_factor_type              excess; ///< sum(in blinds) - (amount+fee) mod n, for conservation kernel
   uint64_t                       to_nonce;
   optional<key_memo_data> key_memo; // FS-1A: PQ memo; recipient_kem MUST bind to to_key's KEM component
   account_id_type fee_payer() const { return GRAPHENE_TEMP_ACCOUNT; }
   void validate() const;
   share_type calculate_fee(const fee_params_t&) const;
};

struct key_to_account_transfer_operation : public base_operation
{
   struct fee_params_t {
      uint64_t fee = 5 * GRAPHENE_BLOCKCHAIN_PRECISION;
   };
   asset                 fee;
   pq_key_hash_type      from;
   pq_public_key_type    from_key;
   account_id_type       to;
   share_type            amount;
   uint64_t              from_nonce;
   vector<char>          signature;
   optional<memo_data> memo; // FS-1A: account path memo via pq_memo_key
   account_id_type fee_payer() const { return GRAPHENE_TEMP_ACCOUNT; }
   void validate() const;
   share_type calculate_fee(const fee_params_t&) const;
};

} } // graphene::protocol

FC_REFLECT( graphene::protocol::key_to_key_transfer_operation::fee_params_t,
            (fee) )
FC_REFLECT( graphene::protocol::key_to_blind_transfer_operation::fee_params_t,
            (fee)(price_per_output) )
FC_REFLECT( graphene::protocol::blind_to_key_transfer_operation::fee_params_t,
            (fee)(price_per_input) )
FC_REFLECT( graphene::protocol::key_to_account_transfer_operation::fee_params_t,
            (fee) )

GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::protocol::key_to_key_transfer_operation::fee_params_t )
GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::protocol::key_to_blind_transfer_operation::fee_params_t )
GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::protocol::blind_to_key_transfer_operation::fee_params_t )
GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::protocol::key_to_account_transfer_operation::fee_params_t )

FC_REFLECT( graphene::protocol::key_to_key_transfer_operation,
            (fee)(from)(from_key)(to)(amount)(from_nonce)(signature)(key_memo) )
FC_REFLECT( graphene::protocol::key_to_blind_transfer_operation,
            (fee)(from)(from_key)(amount)(blinding_factor)(outputs)(from_nonce)(signature)(key_memo) )
FC_REFLECT( graphene::protocol::blind_to_key_transfer_operation,
            (fee)(inputs)(to_key)(to)(amount)(excess)(to_nonce)(key_memo) )
FC_REFLECT( graphene::protocol::key_to_account_transfer_operation,
            (fee)(from)(from_key)(to)(amount)(from_nonce)(signature)(memo) )

GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::protocol::key_to_key_transfer_operation )
GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::protocol::key_to_blind_transfer_operation )
GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::protocol::blind_to_key_transfer_operation )
GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::protocol::key_to_account_transfer_operation )
