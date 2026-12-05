/*
 * Copyright (c) 2026 BitShares contributors.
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
#pragma once

#include <graphene/protocol/base.hpp>

#include <fc/crypto/pq.hpp>
#include <fc/crypto/sha512.hpp>

namespace graphene { namespace protocol {

   /// BSIP PQ-D section 1: SHA-256(pk || salt) || SHA3-256(pk || salt) of a hidden
   /// SLH-DSA-SHAKE-256s recovery key (fc::pq::recovery_commitment), 64 bytes. fc::sha512 is
   /// only the 64-byte container (hex in JSON); no SHA-512 is involved. All zero means "none".
   using pq_recovery_commitment_type = fc::sha512;

   /// Converts the fc representation
   pq_recovery_commitment_type to_recovery_commitment( const fc::pq::recovery_commitment_type& c );

   /// true if @p c is not the all-zero value
   bool is_set( const pq_recovery_commitment_type& c );

   /**
    * @brief Confirm the recovery commitment that was set when the account was created
    * (BSIP PQ-D section 1, registrar backdoor protection)
    * @ingroup operations
    *
    * Requires the account's owner authority, which must be dual-family (PQ-A section 6). A
    * commitment set with account_update (an owner change) is confirmed already.
    */
   struct recovery_commitment_confirm_operation : public base_operation
   {
      struct fee_params_t { uint64_t fee = 1 * GRAPHENE_BLOCKCHAIN_PRECISION; };

      asset            fee;
      account_id_type  account;
      extensions_type  extensions;

      account_id_type fee_payer()const { return account; }
      void            validate()const override;
      void get_required_owner_authorities( flat_set<account_id_type>& a )const override { a.insert( account ); }
      void get_required_active_authorities( flat_set<account_id_type>& )const override {}
   };

} } // graphene::protocol

FC_REFLECT( graphene::protocol::recovery_commitment_confirm_operation::fee_params_t, (fee) )
FC_REFLECT( graphene::protocol::recovery_commitment_confirm_operation, (fee)(account)(extensions) )

GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::protocol::recovery_commitment_confirm_operation::fee_params_t )
GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::protocol::recovery_commitment_confirm_operation )
