/*
 * Copyright (c) 2025 Contributors to the BitShares PQC Build Space
 *
 * The MIT License
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
 * THE SOFTWARE.
 */
#pragma once
#include <graphene/protocol/base.hpp>
#include <graphene/protocol/asset.hpp>
#include <graphene/protocol/authority.hpp>
#include <graphene/protocol/memo.hpp>
#include <graphene/protocol/pq_key.hpp>
#include <graphene/protocol/types.hpp>
#include <graphene/protocol/key_memo.hpp>

#include <fc/exception/exception.hpp>

#include <cstdint>
#include <string>
#include <vector>
#include <optional>
#include <array>

namespace graphene { namespace protocol {

/**
 * @ingroup operations
 *
 * BTS-KA-1 Operation 81: key_transfer_operation
 *
 * Sender pays an amount of an asset to a 20-byte PQ key hash. No account is
 * created; the chain lazily creates or credits exactly one key_balance_object
 * per (key hash, asset) pair. The raw PQ public key is not published — only
 * its hash rides the wire. An optional memo is ML-KEM-1024-encapsulated to the
 * recipient key (BSIP-139 pq_ciphertext slot); classical from/to fields stay
 * null on this op.
 */
struct key_transfer_operation : public base_operation
{
   struct fee_params_t {
      uint64_t fee                    = 20 * GRAPHENE_BLOCKCHAIN_PRECISION;
      uint32_t price_per_kbyte        = 10 * GRAPHENE_BLOCKCHAIN_PRECISION;
      uint64_t key_balance_create_fee = 5  * GRAPHENE_BLOCKCHAIN_PRECISION;
   };

   asset              fee;
   account_id_type    from;        // sender is an existing account
   pq_key_hash_type   to_key_hash; // 20-byte target
   asset              amount;
   optional<memo_data> memo;        // classical fields stay null; payload in pq_ciphertext
   optional<key_memo_data> key_memo; // FS-1A: PQ memo for hash recipients; binding assert ties recipient_kem to to_key_hash
   extensions_type    extensions;

   account_id_type fee_payer() const { return from; }
   void validate() const;
   share_type calculate_fee(const fee_params_t& k) const;
};

/**
 * @ingroup operations
 *
 * BTS-KA-1 Operation 82: key_claim_operation
 *
 * The holder of the PQ private key sweeps one or more key balances into an
 * existing account of their choice. Authorization is the PQ signature itself
 * — the balance_claim_operation pattern. Fee: zero.
 */
struct key_claim_operation : public base_operation
{
   struct fee_params_t {};

   asset                       fee;                 // zero, balance_claim precedent
   account_id_type             deposit_to_account;
   pq_public_key_type          balance_owner_key;    // raw PQ key revealed at claim
   vector<key_balance_id_type> balances_to_claim;   // explicit, non-empty

   account_id_type fee_payer() const { return deposit_to_account; }
   share_type calculate_fee(const fee_params_t&) const { return 0; }
   void validate() const;
   // BTS-KA-1 spec4.4: key_claim authorization is the PQ signature itself
   // (balance_owner_key); deposit_to_account is the destination of the swept
   // balance, not an authorizer. The generic operation visitor inserts
   // fee_payer() into the required-active set; remove it here so the deposit
   // account is not required to sign. Per-op scope, so multi-op transactions
   // that genuinely need deposit_to_account still require it from that op.
   void get_required_active_authorities( flat_set<account_id_type>& active ) const
   {
      active.erase( deposit_to_account );
   }
   void get_required_authorities(vector<authority>& a) const
   {
      a.push_back( authority(1, balance_owner_key, 1) );  // PQ authority entry
   }
};

/**
 * @ingroup operations
 *
 * BTS-KA-1 Operation 83: key_account_create_operation
 *
 * The holder atomically purchases the name attribute: registers a chosen name
 * under the existing name rules, materializes a new account (the chain-assigned
 * account_id is created here — both account_name and account_id are attributes
 * purchased at this moment), binds owner/active authority to the PQ key, sweeps
 * all key balances of that key into the new account, and pays the name fee
 * either from the swept core balance or from an optional fee_paying_account.
 */
struct key_account_create_operation : public base_operation
{
   struct fee_params_t {   // name-fee model mirrors account_create_operation
      uint64_t basic_fee       = 5    * GRAPHENE_BLOCKCHAIN_PRECISION;
      uint64_t premium_fee     = 2000 * GRAPHENE_BLOCKCHAIN_PRECISION;
      uint32_t price_per_kbyte = GRAPHENE_BLOCKCHAIN_PRECISION;
   };

   asset                     fee;
   string                    name;              // the purchased attribute
   pq_public_key_type        key;               // raw PQ key published here, first time
   optional<account_id_type> fee_paying_account; // registrar-style fee payer; else swept core balance pays
   optional<memo_data>       memo; // FS-1A: optional memo to the new account via pq_memo_key
   extensions_type           extensions;

   account_id_type fee_payer() const
   {
      return fee_paying_account.valid() ? *fee_paying_account : account_id_type();
   }
   // BTS-KA-1 spec §4.5: signature authority is the PQ key itself, plus the
   // active authority of fee_paying_account when set. fee_payer() already
   // inserts fee_paying_account into required_active via the generic visitor;
   // we add the PQ key authority here.
   void get_required_authorities( vector<authority>& a ) const
   {
      a.push_back( authority( 1, key, 1 ) );  // PQ key authority
   }
   // BTS-KA-1 spec §4.5: signature authority is the PQ key itself, plus the
   // active authority of fee_paying_account when set. When fee_paying_account
   // is unset, fee_payer() returns the committee account — we never add it to
   // required-active (the swept core balance pays instead).
   void get_required_active_authorities( flat_set<account_id_type>& active ) const
   {
      if ( fee_paying_account.valid() )
         active.insert( *fee_paying_account );
   }
   // BTS-KA-1 spec §4.5: impacted accounts = fee_paying_account when set;
   // empty otherwise (new account id not knowable client-side pre-apply).
   void get_impacted_accounts( flat_set<account_id_type>& a ) const
   {
      if ( fee_paying_account.valid() )
         a.insert( *fee_paying_account );
   }
   share_type calculate_fee(const fee_params_t& k) const;
   void validate() const;
};

} } // graphene::protocol

FC_REFLECT( graphene::protocol::key_transfer_operation::fee_params_t,
            (fee)(price_per_kbyte)(key_balance_create_fee) )
FC_REFLECT( graphene::protocol::key_claim_operation::fee_params_t, )
FC_REFLECT( graphene::protocol::key_account_create_operation::fee_params_t,
            (basic_fee)(premium_fee)(price_per_kbyte) )

GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::protocol::key_transfer_operation::fee_params_t )
GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::protocol::key_claim_operation::fee_params_t )
GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::protocol::key_account_create_operation::fee_params_t )
FC_REFLECT( graphene::protocol::key_transfer_operation,
            (fee)(from)(to_key_hash)(amount)(memo)(key_memo)(extensions) )
FC_REFLECT( graphene::protocol::key_claim_operation,
            (fee)(deposit_to_account)(balance_owner_key)(balances_to_claim) )
FC_REFLECT( graphene::protocol::key_account_create_operation,
            (fee)(name)(key)(fee_paying_account)(memo)(extensions) )

GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::protocol::key_transfer_operation::fee_params_t )
GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::protocol::key_claim_operation::fee_params_t )
GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::protocol::key_account_create_operation::fee_params_t )
GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::protocol::key_transfer_operation )
GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::protocol::key_claim_operation )
GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::protocol::key_account_create_operation )
