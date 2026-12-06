/*
 * Copyright (c) 2018 jmjatlanta and contributors.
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

#include <fc/time.hpp>
#include <graphene/protocol/base.hpp>
#include <graphene/protocol/asset.hpp>
#include <graphene/protocol/memo.hpp>
#include <graphene/protocol/pq_memo.hpp>
#include <algorithm> // std::max

namespace graphene { namespace protocol {
      typedef fc::ripemd160    htlc_algo_ripemd160;
      typedef fc::sha1         htlc_algo_sha1;
      typedef fc::sha256       htlc_algo_sha256;
      typedef fc::hash160      htlc_algo_hash160;

      /// HTLC v2 (BSIP PQ-E section 4, from HF-PQ1): a SHA3-256 preimage hash. A type of its
      /// own, because SHA-256 already uses fc::sha256 in htlc_hash; serialized as 32 bytes.
      struct htlc_algo_sha3_256
      {
         fc::sha256 hash;
         static htlc_algo_sha3_256 hash_of( const char* data, uint32_t size );
         friend bool operator==( const htlc_algo_sha3_256& a, const htlc_algo_sha3_256& b ) { return a.hash == b.hash; }
      };

      typedef fc::static_variant<
         htlc_algo_ripemd160,
         htlc_algo_sha1,
         htlc_algo_sha256,
         htlc_algo_hash160,
         htlc_algo_sha3_256
      > htlc_hash;

      struct htlc_create_operation : public base_operation 
      {
         struct fee_params_t {
            uint64_t fee = 1 * GRAPHENE_BLOCKCHAIN_PRECISION;
            uint64_t fee_per_day = 1 * GRAPHENE_BLOCKCHAIN_PRECISION;
         };

         // paid to network
         asset fee;
         // where the held monies are to come from
         account_id_type from;
         // where the held monies will go if the preimage is provided
         account_id_type to;
         // the amount to hold
         asset amount;
         // the (typed) hash of the preimage
         htlc_hash preimage_hash;
         // the size of the preimage
         uint16_t preimage_size;
         // The time the funds will be returned to the source if not claimed
         uint32_t claim_period_seconds;
         
         // additional extensions
         struct additional_options_type
         {
            fc::optional<memo_data> memo;
            /// BSIP PQ-E section 3, HF-PQ1: memo encrypted to the memo_pq_key of "to".
            /// Mutually exclusive with @ref memo.
            fc::optional<memo_data_v2> memo_v2;
         };
         extension<additional_options_type> extensions;

         /***
          * @brief Does simple validation of this object
          */
         void validate()const;
         
         /**
          * @brief who will pay the fee
          */
         account_id_type fee_payer()const { return from; }

         /****
          * @brief calculates the fee to be paid for this operation
          */
         share_type calculate_fee(const fee_params_t& fee_params, uint32_t fee_per_kb)const;
      };

      struct htlc_redeem_operation : public base_operation
      {
         struct fee_params_t {
            uint64_t fee = 1 * GRAPHENE_BLOCKCHAIN_PRECISION;
            uint64_t fee_per_kb = 1 * GRAPHENE_BLOCKCHAIN_PRECISION;
         };
         
         // paid to network
         asset fee;
         // the object we are attempting to update
         htlc_id_type htlc_id;
         // who is attempting to update the transaction
         account_id_type redeemer;
         // the preimage (not used if after epoch timeout)
         std::vector<char> preimage;
         // for future expansion
         extensions_type extensions; 

         /***
          * @brief Perform obvious checks to validate this object
          */
    	   void validate()const;
         
         /**
          * @brief Who is to pay the fee
          */
         account_id_type fee_payer()const { return redeemer; }

         /****
          * @brief calculates the fee to be paid for this operation
          */
         share_type calculate_fee(const fee_params_t& fee_params)const;
      };

      /**
       * virtual op to assist with notifying related parties
       */
      struct htlc_redeemed_operation : public base_operation
      {
         struct fee_params_t {};

         htlc_redeemed_operation() {}
         htlc_redeemed_operation( htlc_id_type htlc_id, account_id_type from, account_id_type to,
               account_id_type redeemer, asset amount, const htlc_hash& preimage_hash, uint16_t preimage_size,
               const std::vector<char>& preimage ) :
               htlc_id(htlc_id), from(from), to(to), redeemer(redeemer), amount(amount),
               htlc_preimage_hash(preimage_hash), htlc_preimage_size(preimage_size), preimage(preimage) {}

         account_id_type fee_payer()const { return to; }
         void validate()const { FC_ASSERT( !"virtual operation" ); }

         share_type      calculate_fee(const fee_params_t& k)const { return 0; }

         htlc_id_type htlc_id;
         account_id_type from, to, redeemer;
         asset amount;
         htlc_hash htlc_preimage_hash;
         uint16_t htlc_preimage_size;

         asset fee;
         std::vector<char> preimage;
      };

      struct htlc_extend_operation : public base_operation
      {
         struct fee_params_t {
            uint64_t fee = 1 * GRAPHENE_BLOCKCHAIN_PRECISION;
            uint64_t fee_per_day = 1 * GRAPHENE_BLOCKCHAIN_PRECISION;
         };
         
         // paid to network
         asset fee;
         // the object we are attempting to update
         htlc_id_type htlc_id;
         // who is attempting to update the transaction
         account_id_type update_issuer;
         // how much to add
         uint32_t seconds_to_add;
         // for future expansion
         extensions_type extensions; 

         /***
          * @brief Perform obvious checks to validate this object
          */
         void validate()const;
         
         /**
          * @brief Who is to pay the fee
          */
         account_id_type fee_payer()const { return update_issuer; }

         /****
          * @brief calculates the fee to be paid for this operation
          */
         share_type calculate_fee(const fee_params_t& fee_params)const;
      };

      struct htlc_refund_operation : public base_operation
      {
         struct fee_params_t {};

         htlc_refund_operation(){}
         htlc_refund_operation( const htlc_id_type& htlc_id,
               const account_id_type& htlc_from, const account_id_type& htlc_to, const asset& amount,
               const htlc_hash& preimage_hash, uint16_t preimage_size ) :
               htlc_id(htlc_id), to(htlc_from), original_htlc_recipient(htlc_to), htlc_amount(amount),
               htlc_preimage_hash(preimage_hash), htlc_preimage_size(preimage_size) {}

         account_id_type fee_payer()const { return to; }
         void            validate()const { FC_ASSERT( !"virtual operation" ); }

         /// This is a virtual operation; there is no fee
         share_type      calculate_fee(const fee_params_t& k)const { return 0; }

         asset fee;

         htlc_id_type htlc_id; // of the associated htlc object; it is deleted during emittance of this operation
         account_id_type to, original_htlc_recipient;
         account_id_type htlc_from() const { return to; };
         account_id_type htlc_to()   const { return original_htlc_recipient; };
         asset htlc_amount;
         htlc_hash htlc_preimage_hash;
         uint16_t htlc_preimage_size;
      };
   } 
}

FC_REFLECT( graphene::protocol::htlc_algo_sha3_256, (hash) )
FC_REFLECT_TYPENAME( graphene::protocol::htlc_hash )

FC_REFLECT( graphene::protocol::htlc_create_operation::fee_params_t, (fee) (fee_per_day) )
FC_REFLECT( graphene::protocol::htlc_create_operation::additional_options_type, (memo)(memo_v2))
FC_REFLECT( graphene::protocol::htlc_redeem_operation::fee_params_t, (fee) (fee_per_kb) )
FC_REFLECT( graphene::protocol::htlc_redeemed_operation::fee_params_t, ) // VIRTUAL
FC_REFLECT( graphene::protocol::htlc_extend_operation::fee_params_t, (fee) (fee_per_day))
FC_REFLECT( graphene::protocol::htlc_refund_operation::fee_params_t, ) // VIRTUAL

FC_REFLECT( graphene::protocol::htlc_create_operation,
      (fee)(from)(to)(amount)(preimage_hash)(preimage_size)(claim_period_seconds)(extensions))
FC_REFLECT( graphene::protocol::htlc_redeem_operation, (fee)(htlc_id)(redeemer)(preimage)(extensions))
FC_REFLECT( graphene::protocol::htlc_redeemed_operation,
      (fee)(htlc_id)(from)(to)(redeemer)(amount)(htlc_preimage_hash)(htlc_preimage_size)(preimage))
FC_REFLECT( graphene::protocol::htlc_extend_operation, (fee)(htlc_id)(update_issuer)(seconds_to_add)(extensions))
FC_REFLECT( graphene::protocol::htlc_refund_operation,
      (fee)(htlc_id)(to)(original_htlc_recipient)(htlc_amount)(htlc_preimage_hash)(htlc_preimage_size))

GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::protocol::htlc_create_operation::fee_params_t )
GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::protocol::htlc_create_operation::additional_options_type )
GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::protocol::htlc_redeem_operation::fee_params_t )
GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::protocol::htlc_extend_operation::fee_params_t )
GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::protocol::htlc_create_operation )
GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::protocol::htlc_redeem_operation )
GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::protocol::htlc_redeemed_operation )
GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::protocol::htlc_extend_operation )
GRAPHENE_DECLARE_EXTERNAL_SERIALIZATION( graphene::protocol::htlc_refund_operation )
