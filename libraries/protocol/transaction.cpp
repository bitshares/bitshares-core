/*
 * Copyright (c) 2015 Cryptonomex, Inc., and contributors.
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

#include <graphene/protocol/transaction.hpp>
#include <graphene/protocol/block.hpp>
#include <graphene/protocol/exceptions.hpp>
#include <graphene/protocol/fee_schedule.hpp>
#include <graphene/protocol/pts_address.hpp>
#include <graphene/protocol/restriction_predicate.hpp>
#include <graphene/protocol/pq_authorization.hpp>

#include <cstring>
#include <fc/crypto/hybrid.hpp>
#include <fc/crypto/pq_verifier.hpp>
#include <fc/io/raw.hpp>

namespace graphene { namespace protocol {

digest_type processed_transaction::merkle_digest()const
{
   digest_type::encoder enc;
   fc::raw::pack( enc, *this );
   return enc.result();
}

digest_type transaction::digest()const
{
   digest_type::encoder enc;
   fc::raw::pack( enc, *this );
   return enc.result();
}

digest_type transaction::sig_digest( const chain_id_type& chain_id )const
{
   digest_type::encoder enc;
   fc::raw::pack( enc, chain_id );
   fc::raw::pack( enc, *this );
   return enc.result();
}

digest_type transaction::pq_leg_digest( const chain_id_type& chain_id )const
{
   // BSIP-147 base digest: SHA-256("BTS-PQ-HYBRID/v1" || chain_id || tx_digest).
   // Excludes pq_signatures (pq_gated field) by packing in legacy format.
   // Per-key key_id is added by check_authority() for each PQ signature.
   fc::raw::scoped_pq_format fmt( fc::raw::pq_format::legacy );
   digest_type::encoder enc;
   fc::raw::pack( enc, std::string( "BTS-PQ-HYBRID/v1" ) );
   fc::raw::pack( enc, chain_id );
   fc::raw::pack( enc, this->digest() );
   return enc.result();
}

void transaction::validate() const
{
   FC_ASSERT( operations.size() > 0, "A transaction must have at least one operation", ("trx",*this) );
   for( const auto& op : operations )
      operation_validate(op);
}

uint64_t transaction::get_packed_size() const
{
   return fc::raw::pack_size(*this);
}

const transaction_id_type& transaction::id() const
{
   // Format-keyed caching: recompute if serialization format changed
   if( _tx_id_format != fc::raw::get_pq_format() )
   {
      _tx_id_buffer = transaction_id_type();
      _tx_id_format = fc::raw::get_pq_format();
   }
   if( 0 == _tx_id_buffer._hash[0].value() )
   {
      auto h = digest();
      memcpy(_tx_id_buffer._hash, h._hash, std::min(sizeof(_tx_id_buffer), sizeof(h)));
   }
   return _tx_id_buffer;
}

const signature_type& graphene::protocol::signed_transaction::sign(const private_key_type& key, const chain_id_type& chain_id)
{
   digest_type h = sig_digest( chain_id );
   signatures.push_back(key.sign_compact(h));
   return signatures.back();
}

signature_type graphene::protocol::signed_transaction::sign(const private_key_type& key, const chain_id_type& chain_id)const
{
   // Sign the base-transaction digest, never the signatures themselves:
   // packing *this would fold pq_signatures into the signed message.
   return key.sign_compact( sig_digest( chain_id ) );
}

void transaction::set_expiration( fc::time_point_sec expiration_time )
{
    expiration = expiration_time;
}

void transaction::set_reference_block( const block_id_type& reference_block )
{
   ref_block_num = boost::endian::endian_reverse(reference_block._hash[0].value());
   ref_block_prefix = reference_block._hash[1].value();
}

void transaction::get_required_authorities( flat_set<account_id_type>& active,
                                            flat_set<account_id_type>& owner,
                                            vector<authority>& other,
                                            bool ignore_custom_operation_required_auths )const
{
   for( const auto& op : operations )
      operation_get_required_authorities( op, active, owner, other, ignore_custom_operation_required_auths );
   for( const auto& account : owner )
      active.erase( account );
}


const flat_set<public_key_type> empty_keyset;

struct sign_state
{
      /** returns true if we have a signature for this key or can
       * produce a signature for this key, else returns false.
       */
      bool signed_by( const public_key_type& k )
      {
         auto itr = provided_signatures.find(k);
         if( itr == provided_signatures.end() )
         {
            auto pk = available_keys.find(k);
            if( pk  != available_keys.end() )
               return provided_signatures[k] = true;
            return false;
         }
         return itr->second = true;
      }

      optional<map<address,public_key_type>> available_address_sigs;
      optional<map<address,public_key_type>> provided_address_sigs;

      bool signed_by( const address& a ) {
         if( !available_address_sigs ) {
            available_address_sigs = std::map<address,public_key_type>();
            provided_address_sigs = std::map<address,public_key_type>();
            for( auto& item : available_keys ) {
             (*available_address_sigs)[ address(pts_address(static_cast<fc::ecc::public_key>(item), false) ) ] = item; // verison = 56 (default)
             (*available_address_sigs)[ address(pts_address(static_cast<fc::ecc::public_key>(item), true) ) ] = item; // verison = 56 (default)
             (*available_address_sigs)[ address(pts_address(static_cast<fc::ecc::public_key>(item), false, 0) ) ] = item;
             (*available_address_sigs)[ address(pts_address(static_cast<fc::ecc::public_key>(item), true, 0) ) ] = item;
             (*available_address_sigs)[ address(item) ] = item;
            }
            for( auto& item : provided_signatures ) {
             (*provided_address_sigs)[ address(pts_address(static_cast<fc::ecc::public_key>(item.first), false) ) ] = item.first; //verison 56 (default)
             (*provided_address_sigs)[ address(pts_address(static_cast<fc::ecc::public_key>(item.first), true) ) ] = item.first; // verison = 56 (default)
             (*provided_address_sigs)[ address(pts_address(static_cast<fc::ecc::public_key>(item.first), false, 0) ) ] = item.first;
             (*provided_address_sigs)[ address(pts_address(static_cast<fc::ecc::public_key>(item.first), true, 0) ) ] = item.first;
             (*provided_address_sigs)[ address(item.first) ] = item.first;
            }
         }
         auto itr = provided_address_sigs->find(a);
         if( itr == provided_address_sigs->end() )
         {
            auto aitr = available_address_sigs->find(a);
            if( aitr != available_address_sigs->end() ) {
               auto pk = available_keys.find(aitr->second);
               if( pk != available_keys.end() )
                  return provided_signatures[aitr->second] = true;
               return false;
            }
         }
         return provided_signatures[itr->second] = true;
      }

      bool check_authority( account_id_type id )
      {
         if( approved_by.find(id) != approved_by.end() ) return true;
         return check_authority( get_active(id) ) || ( allow_non_immediate_owner && check_authority( get_owner(id) ) );
      }

      /**
       *  Checks to see if we have signatures of the active authorites of
       *  the accounts specified in authority or the keys specified.
       */
      bool check_authority( const authority* au, uint32_t depth = 0 )
      {
         if( au == nullptr ) return false;
         const authority& auth = *au;

         uint64_t total_weight = 0;
         uint64_t verified_pq_weight = 0;
         bool has_pq_signature = false;

         for( const auto& k : auth.key_auths )
            if( signed_by( k.first ) )
            {
               total_weight += k.second;
            }

         for( const auto& k : auth.address_auths )
            if( signed_by( k.first ) )
            {
               total_weight += k.second;
            }

         for( const auto& k : auth.pq_key_auths.value )
         {
            // Dual-verifier gate (BSIP-146): when dual verification is required
            // but unavailable, fail closed for PQ — skip all PQ weight so the
            // threshold cannot be met via PQ alone. Classical signatures are
            // unaffected; the GOV-21 preverify fast path is gated by the same
            // check because an unavailable second backend cannot vouch for any
            // PQ leg.
            if( fc::dual_verification_required() && !fc::dual_verification_available() )
               break;

            if( _pq_sigs )
            {
               fc::sha256 key_ref = k.first.key_id();
               const pq_signature_type* pq_sig = _pq_sigs->find_signature( key_ref );
               if( !pq_sig ) continue;

               // BSIP-147: per-key digest = SHA-256(base_digest || key_id)
               fc::sha256 per_key_digest;
               {
                  fc::sha256::encoder enc;
                  fc::raw::pack( enc, _pq_leg_digest );
                  fc::raw::pack( enc, key_ref );
                  per_key_digest = enc.result();
               }

               uint8_t tag = pq_sig->which();
               const std::vector<char>& sig = pq_sig->sig();

               // GOV-14: Route PQ signature verification through the fc codec
               // registry instead of a hand-rolled switch. The registry is the
               // single source of truth for PQ signature sizes and verification
               // functions, preventing size-table drift between the registry
               // and the verification path.
               const auto& codec = fc::pq_codec_registry::lookup( tag );

               if( k.first.which() != 0 ) break;
               if( sig.size() != codec.signature_size ) break;

               // Verify the PQ leg through the registry. For tag 0 (ML-DSA-87),
               // the message is per_key_digest. For tag 3 (Hybrid), we first
               // parse the hybrid envelope, compute the hybrid leg digest, and
               // verify the PQ leg against that digest.
               // GOV-21: a token from parallel precompute skips the serial
               // crypto verify. The token binds chain_id, key_ref and exact
               // signature bytes, so a mutated signature cannot reuse it.
               bool pq_verified = false;
               if( tag == 0 && _pq_sigs->was_preverified(
                      signed_transaction::pq_preverify_token( _chain_id, key_ref, sig ) ) )
               {
                  pq_verified = true;
               }
               else if( tag == 0 && fc::dual_verification_required() && fc::dual_verification_available() )
               {
                  // ML-DSA-87 PQ leg verified by two independent backends.
                  // Both must agree for verify_result::verified() to return true.
                  fc::mldsa87_public_key pk( k.first.data() );
                  fc::verify_result vr = fc::pq_dual_verify(
                     pk,
                     std::vector<char>( per_key_digest.data(), per_key_digest.data() + 32 ),
                     sig );
                  pq_verified = vr.verified();
               }
               else if( tag == 3 )
               {
                  fc::hybrid_signature hyb( sig );
                  auto hyb_full = pq_signature_store::hybrid_leg_digest(
                     _chain_id, _full_tx_digest, hyb.classical_signature(),
                     k.first.key_id() );
                  // Use full 48-byte SHA-384 hybrid leg digest (matches Python, JS, and test fixture).
                  // DA-11 fix: was truncating to 32 bytes, breaking cross-repo hybrid interop.
                  std::vector<char> hyb_leg_msg(
                     hyb_full.data(), hyb_full.data() + hyb_full.size() );

                  if( fc::dual_verification_required() )
                  {
                     if( !fc::dual_verification_available() )
                     {
                        // PQ-DV-02 fix: Dual verification required but second backend unavailable.
                        // Fail closed - reject hybrid signature rather than falling back to single verification.
                        pq_verified = false;
                     }
                     else
                     {
                        // Hybrid PQ leg is ML-DSA-87; verify with two backends.
                        // Extract the ML-DSA-87 leg from the hybrid envelope first.
                        fc::mldsa87_public_key pk( k.first.data() );
                        fc::verify_result vr = fc::pq_dual_verify( pk, hyb_leg_msg, hyb.mldsa87_signature() );
                        pq_verified = vr.verified();
                     }
                  }
                  else
                  {
                     // Dual verification not required - use single verification
                     pq_verified = fc::pq_codec_registry::verify_leg( tag,
                        k.first.data(), hyb_leg_msg, sig );
                  }

                  if( pq_verified )
                  {
                     // CORE-04: verify the classical leg of the hybrid signature
                     // Recover the public key from the compact signature and check
                     // it against the authority's key_auths.
                     fc::ecc::compact_signature cs;
                     memcpy( cs.data(), hyb.classical_signature().data(), 65 );
                     fc::ecc::public_key classical_pk( cs, _full_tx_digest );
                     if( auth.key_auths.find( classical_pk ) == auth.key_auths.end() )
                        pq_verified = false;
                  }
               }
               else
               {
                  pq_verified = fc::pq_codec_registry::verify_leg( tag,
                     k.first.data(),
                     std::vector<char>( per_key_digest.data(), per_key_digest.data() + 32 ),
                     sig );
               }

               if( !pq_verified )
                  break;

               verified_pq_weight += k.second;
               has_pq_signature = true;
               pq_any_verified = true;
            }
         }

         // PQ weight is additive: sum verified PQ key weights, return true
         // when total (classical + verified PQ) >= threshold. Do not require
         // every PQ key to verify (CORE-01).
         total_weight += verified_pq_weight;

         // CD-01: After sunset, reject classical-only authorities
         // (require at least one verified PQ signature)
         if( _pq_sunset_reached && !has_pq_signature )
            return false;

         if( total_weight >= auth.weight_threshold )
            return true;

         for( const auto& a : auth.account_auths )
         {
            if( approved_by.find(a.first) == approved_by.end() )
            {
               if( depth == max_recursion )
                  continue;
               if( check_authority( get_active( a.first ), depth+1 )
                     || ( allow_non_immediate_owner && check_authority( get_owner( a.first ), depth+1 ) ) )
               {
                  approved_by.insert( a.first );
                  total_weight += a.second;
                  if( total_weight >= auth.weight_threshold )
                     return true;
               }
            }
            else
            {
               total_weight += a.second;
               if( total_weight >= auth.weight_threshold )
                  return true;
            }
         }
         return total_weight >= auth.weight_threshold;
      }

      bool remove_unused_signatures()
      {
         vector<public_key_type> remove_sigs;
         for( const auto& sig : provided_signatures )
            if( !sig.second ) remove_sigs.push_back( sig.first );

         for( auto& sig : remove_sigs )
            provided_signatures.erase(sig);

         return remove_sigs.size() != 0;
      }

      sign_state( const chain_id_type& chain_id,
                  const flat_set<public_key_type>& sigs,
                  const std::function<const authority*(account_id_type)>& active,
                  const std::function<const authority*(account_id_type)>& owner,
                  bool allow_owner,
                  uint32_t max_recursion_depth = GRAPHENE_MAX_SIG_CHECK_DEPTH,
                  const flat_set<public_key_type>& keys = empty_keyset,
                  const pq_signature_store* pq_sigs = nullptr,
                  const fc::sha256& pq_leg_digest = fc::sha256(),
                  const fc::sha256& full_tx_digest = fc::sha256(),
                  bool pq_sunset_reached = false )
      :  _chain_id(chain_id),
         get_active(active),
         get_owner(owner),
         allow_non_immediate_owner(allow_owner),
         max_recursion(max_recursion_depth),
         available_keys(keys),
         _pq_sigs(pq_sigs),
         _pq_leg_digest(pq_leg_digest),
         _full_tx_digest(full_tx_digest),
         _pq_sunset_reached(pq_sunset_reached)
      {
         for( const auto& key : sigs )
            provided_signatures[ key ] = false;
         approved_by.insert( GRAPHENE_TEMP_ACCOUNT  );
      }

      const chain_id_type&                  _chain_id;
      const std::function<const authority*(account_id_type)>& get_active;
      const std::function<const authority*(account_id_type)>& get_owner;

      const bool                       allow_non_immediate_owner;
      const uint32_t                   max_recursion;
      const flat_set<public_key_type>& available_keys;
      const pq_signature_store*        _pq_sigs;
      const fc::sha256&                  _pq_leg_digest;
      const fc::sha256&                  _full_tx_digest;
      const bool                       _pq_sunset_reached;

      flat_map<public_key_type,bool>   provided_signatures;
      flat_set<account_id_type>        approved_by;

      // GOV-6: set true when any PQ signature in any authority is
      // cryptographically verified during this verify_authority call.
      bool                             pq_any_verified = false;
};


void verify_authority( const chain_id_type& chain_id,
                       const vector<operation>& ops, const flat_set<public_key_type>& sigs,
                       const std::function<const authority*(account_id_type)>& get_active,
                       const std::function<const authority*(account_id_type)>& get_owner,
                       const custom_authority_lookup& get_custom,
                       bool allow_non_immediate_owner,
                       bool ignore_custom_operation_required_auths,
                       uint32_t max_recursion_depth,
                       bool  allow_committee,
                       const flat_set<account_id_type>& active_aprovals,
                       const flat_set<account_id_type>& owner_approvals,
                       const pq_signature_store* pq_sigs,
                       const fc::sha256& pq_leg_digest,
                       const fc::sha256& full_tx_digest,
                       bool pq_sunset_reached,
                       bool* pq_any_verified )
{
   rejected_predicate_map rejected_custom_auths;
   try {
   flat_set<account_id_type> required_active;
   flat_set<account_id_type> required_owner;
   vector<authority> other;

   sign_state s( chain_id, sigs, get_active, get_owner, allow_non_immediate_owner, max_recursion_depth, empty_keyset, pq_sigs, pq_leg_digest, full_tx_digest, pq_sunset_reached );
   for( auto& id : active_aprovals )
      s.approved_by.insert( id );
   for( auto& id : owner_approvals )
      s.approved_by.insert( id );
   auto approved_by_custom_authority = [&s, &rejected_custom_auths, get_custom = std::move(get_custom)](
           account_id_type account,
           operation op ) mutable {
      auto viable_custom_auths = get_custom( account, op, &rejected_custom_auths );
      for( const auto& auth : viable_custom_auths )
         if( s.check_authority( &auth ) ) return true;
      return false;
   };

   for( const auto& op : ops ) {
      flat_set<account_id_type> operation_required_active;
      operation_get_required_authorities( op, operation_required_active, required_owner, other,
                                          ignore_custom_operation_required_auths );

      auto itr = operation_required_active.begin();
      while ( itr != operation_required_active.end() ) {
         if ( approved_by_custom_authority( *itr, op ) )
            itr = operation_required_active.erase( itr );
         else
            ++itr;
      }

      required_active.insert( operation_required_active.begin(), operation_required_active.end() );
   }

   if( !allow_committee )
      GRAPHENE_ASSERT( required_active.find(GRAPHENE_COMMITTEE_ACCOUNT) == required_active.end(),
                       invalid_committee_approval, "Committee account may only propose transactions" );

   for( const auto& auth : other )
   {
      GRAPHENE_ASSERT( s.check_authority(&auth), tx_missing_other_auth, "Missing Authority", ("auth",auth)("sigs",sigs) );
   }

   // fetch all of the top level authorities
   for( auto id : required_owner )
   {
      GRAPHENE_ASSERT( owner_approvals.find(id) != owner_approvals.end() ||
                       s.check_authority(get_owner(id)),
                       tx_missing_owner_auth, "Missing Owner Authority ${id}", ("id",id)("auth",*get_owner(id)) );
   }

   for( auto id : required_active )
   {
      GRAPHENE_ASSERT( s.check_authority(id) ||
                       s.check_authority(get_owner(id)),
                       tx_missing_active_auth, "Missing Active Authority ${id}",
                       ("id",id)("auth",*get_active(id))("owner",*get_owner(id)) );
   }

   GRAPHENE_ASSERT(
      !s.remove_unused_signatures(),
      tx_irrelevant_sig,
      "Unnecessary signature(s) detected"
      );

   if( pq_any_verified )
      *pq_any_verified = s.pq_any_verified;
} FC_CAPTURE_AND_RETHROW( (rejected_custom_auths)(ops)(sigs) ) }


bool signed_transaction::has_only_legacy_signatures() const
{
   // Legacy signatures are fc::ecc::compact_signature (65 bytes).
   // A transaction carries PQ signatures only when pq_signatures is non-empty,
   // so it is legacy-only exactly when the gated PQ signature list is empty.
   return pq_signatures.value.empty();
}


fc::sha256 signed_transaction::pq_preverify_token( const chain_id_type& chain_id,
                                                    const fc::sha256& key_ref,
                                                    const std::vector<char>& sig )
{
   fc::sha256::encoder enc;
   fc::raw::pack( enc, chain_id );
   fc::raw::pack( enc, key_ref );
   fc::raw::pack( enc, sig );
   return enc.result();
}

void signed_transaction::mark_pq_preverified( const pq_signature_type& sig,
                                              const chain_id_type& chain_id )const
{
   _pq_preverified.insert( pq_preverify_token( chain_id, sig.key_ref(), sig.sig() ) );
}

bool signed_transaction::is_pq_preverified( const pq_signature_type& sig,
                                            const chain_id_type& chain_id )const
{
   return _pq_preverified.find( pq_preverify_token( chain_id, sig.key_ref(), sig.sig() ) )
          != _pq_preverified.end();
}

void signed_transaction::clear_pq_preverified()const
{
   _pq_preverified.clear();
}

const flat_set<public_key_type>& signed_transaction::get_signature_keys( const chain_id_type& chain_id )const
{ try {
   auto d = sig_digest( chain_id );
   flat_set<public_key_type> result;
   for( const auto&  sig : signatures )
   {
      // All signatures are fc::ecc::compact_signature (legacy secp256k1).
      const auto& compact_sig = sig;
      GRAPHENE_ASSERT(
         result.insert( fc::ecc::public_key( compact_sig, d ) ).second,
            tx_duplicate_sig,
            "Duplicate Signature detected" );
   }
   _signees = std::move( result );
   return _signees;
} FC_CAPTURE_AND_RETHROW() }


set<public_key_type> signed_transaction::get_required_signatures( const chain_id_type& chain_id,
                                                                  const flat_set<public_key_type>& available_keys,
                                                                  const std::function<const authority*(account_id_type)>& get_active,
                                                                  const std::function<const authority*(account_id_type)>& get_owner,
                                                                  bool allow_non_immediate_owner,
                                                                  bool ignore_custom_operation_required_authorities,
                                                                  uint32_t max_recursion_depth )const
{
   flat_set<account_id_type> required_active;
   flat_set<account_id_type> required_owner;
   vector<authority> other;
   get_required_authorities( required_active, required_owner, other, ignore_custom_operation_required_authorities );

   const flat_set<public_key_type>& signature_keys = get_signature_keys(chain_id);
   sign_state s( chain_id, signature_keys, get_active, get_owner, allow_non_immediate_owner, max_recursion_depth, available_keys );

   for( const auto& auth : other )
      s.check_authority( &auth );
   for( auto& owner : required_owner )
      s.check_authority( get_owner( owner ) );
   for( auto& active : required_active )
      s.check_authority( active ) || s.check_authority( get_owner( active ) );

   s.remove_unused_signatures();

   set<public_key_type> result;

   for( auto& provided_sig : s.provided_signatures )
      if( available_keys.find( provided_sig.first ) != available_keys.end()
            && signature_keys.find( provided_sig.first ) == signature_keys.end() )
         result.insert( provided_sig.first );

   return result;
}

// BTS-PQ-1 AD-20: collect the authorities that a transaction requires, both
// directly (active/owner of required accounts) and as "other" authorities.
// `other` must outlive the returned pointers.
static vector<const authority*> collect_required_authorities(
      const signed_transaction& trx,
      const std::function<const authority*(account_id_type)>& get_active,
      const std::function<const authority*(account_id_type)>& get_owner,
      bool ignore_custom_operation_required_authorities,
      vector<authority>& other )
{
   flat_set<account_id_type> required_active;
   flat_set<account_id_type> required_owner;
   trx.get_required_authorities( required_active, required_owner, other,
                                 ignore_custom_operation_required_authorities );

   vector<const authority*> auths;
   auths.reserve( other.size() + required_active.size() + required_owner.size() );
   for( const authority& auth : other )
      auths.push_back( &auth );
   for( account_id_type id : required_active )
      if( const authority* a = get_active( id ) )
         auths.push_back( a );
   for( account_id_type id : required_owner )
      if( const authority* a = get_owner( id ) )
         auths.push_back( a );
   return auths;
}

set<pq_public_key_type> signed_transaction::get_required_signatures_pq(
        const chain_id_type& chain_id,
        const flat_set<pq_public_key_type>& available_keys,
        const std::function<const authority*(account_id_type)>& get_active,
        const std::function<const authority*(account_id_type)>& get_owner,
        bool allow_non_immediate_owner,
        bool ignore_custom_operation_required_authorities,
        uint32_t max_recursion_depth )const
{
   vector<authority> other;
   vector<const authority*> auths = collect_required_authorities(
      *this, get_active, get_owner, ignore_custom_operation_required_authorities, other );

   set<pq_public_key_type> result;
   for( const authority* auth : auths )
   {
      // Heaviest available PQ key first, until the authority threshold is met.
      vector<std::pair<weight_type, pq_public_key_type>> candidates;
      for( const auto& entry : auth->pq_key_auths.value )
         if( available_keys.find( entry.first ) != available_keys.end() )
            candidates.emplace_back( entry.second, entry.first );
      std::sort( candidates.begin(), candidates.end(),
                 []( const auto& l, const auto& r ) { return l.first > r.first; } );

      uint64_t weight = 0;
      for( const auto& candidate : candidates )
      {
         if( weight >= auth->weight_threshold )
            break;
         result.insert( candidate.second );
         weight += candidate.first;
      }
   }
   return result;
}

set<pq_public_key_type> signed_transaction::get_potential_signatures_pq(
        const std::function<const authority*(account_id_type)>& get_active,
        const std::function<const authority*(account_id_type)>& get_owner,
        bool allow_non_immediate_owner,
        bool ignore_custom_operation_required_authorities )const
{
   vector<authority> other;
   vector<const authority*> auths = collect_required_authorities(
      *this, get_active, get_owner, ignore_custom_operation_required_authorities, other );

   set<pq_public_key_type> result;
   for( const authority* auth : auths )
      for( const auto& entry : auth->pq_key_auths.value )
         result.insert( entry.first );
   return result;
}

set<pq_public_key_type> signed_transaction::get_signature_keys_pq(
        const std::function<const authority*(account_id_type)>& get_active,
        const std::function<const authority*(account_id_type)>& get_owner,
        bool ignore_custom_operation_required_authorities )const
{
   vector<authority> other;
   vector<const authority*> auths = collect_required_authorities(
      *this, get_active, get_owner, ignore_custom_operation_required_authorities, other );

   // key_id -> key, built once per call. Authorities are small (bounded by
   // max_authority_depth and the per-authority key limits).
   std::map<fc::sha256, pq_public_key_type> by_key_id;
   for( const authority* auth : auths )
      for( const auto& entry : auth->pq_key_auths.value )
         by_key_id.emplace( entry.first.key_id(), entry.first );

   set<pq_public_key_type> result;
   for( const pq_signature_type& sig : pq_signatures.value )
   {
      auto it = by_key_id.find( sig.key_ref() );
      if( it != by_key_id.end() )
         result.insert( it->second );
   }
   return result;
}

set<public_key_type> signed_transaction::minimize_required_signatures(
         const chain_id_type& chain_id,
         const flat_set<public_key_type>& available_keys,
         const std::function<const authority*(account_id_type)>& get_active,
         const std::function<const authority*(account_id_type)>& get_owner,
         const custom_authority_lookup &get_custom,
         bool allow_non_immediate_owner,
         bool ignore_custom_operation_required_auths,
         uint32_t max_recursion )const
{
   set< public_key_type > s = get_required_signatures( chain_id, available_keys, get_active, get_owner,
                                                       allow_non_immediate_owner,
                                                       ignore_custom_operation_required_auths, max_recursion );
   flat_set< public_key_type > result( s.begin(), s.end() );

   for( const public_key_type& k : s )
   {
      result.erase( k );
      try
      {
         graphene::protocol::verify_authority( chain_id, operations, result, get_active, get_owner, get_custom,
                                               allow_non_immediate_owner,ignore_custom_operation_required_auths,
                                               max_recursion );
         continue;  // element stays erased if verify_authority is ok
      }
      catch( const tx_missing_owner_auth& e ) {}
      catch( const tx_missing_active_auth& e ) {}
      catch( const tx_missing_other_auth& e ) {}
      result.insert( k );
   }
   return set<public_key_type>( result.begin(), result.end() );
}

const transaction_id_type& precomputable_transaction::id()const
{
   if( 0 == _tx_id_buffer._hash[0].value() )
      transaction::id();
   return _tx_id_buffer;
}

void precomputable_transaction::validate() const
{
   if( _validated ) return;
   transaction::validate();
   _validated = true;
}

uint64_t precomputable_transaction::get_packed_size()const
{
   if( _packed_size == 0 )
      _packed_size = transaction::get_packed_size();
   return _packed_size;
}

const flat_set<public_key_type>& precomputable_transaction::get_signature_keys( const chain_id_type& chain_id )const
{
   // Strictly we should check whether the given chain ID is same as the one used to initialize the `signees` field.
   // However, we don't pass in another chain ID so far, for better performance, we skip the check.
   if( _signees.empty() )
      signed_transaction::get_signature_keys( chain_id );
   return _signees;
}

void signed_transaction::verify_authority( const chain_id_type& chain_id,
                                           const std::function<const authority*(account_id_type)>& get_active,
                                           const std::function<const authority*(account_id_type)>& get_owner,
                                           const custom_authority_lookup& get_custom,
                                           bool allow_non_immediate_owner,
                                           bool ignore_custom_operation_required_auths,
                                           uint32_t max_recursion,
                                           const pq_signature_store* pq_sigs,
                                           bool* pq_any_verified )const
{ try {
   // Compute format-independent PQ-leg digest (excludes pq_signatures)
   fc::sha256 pq_leg_digest = this->pq_leg_digest( chain_id );

   // Full transaction digest for the classical leg (PLAN I1):
   // SHA-256(chain_id || pack_legacy(transaction base)) == sig_digest.
   // Packing in legacy format excludes pq_signatures, so verification is not
   // self-referential, and is independent of the ambient serialization format.
   fc::sha256 full_tx_digest;
   {
      fc::raw::scoped_pq_format fmt( fc::raw::pq_format::legacy );
      full_tx_digest = sig_digest( chain_id );
   }

   // Pass both digests: pq_leg_digest for PQ signatures, full_tx_digest for classical
   bool local_pq_verified = false;
   graphene::protocol::verify_authority( chain_id, operations, get_signature_keys( chain_id ), get_active, get_owner,
                                         get_custom, allow_non_immediate_owner,
                                         ignore_custom_operation_required_auths, max_recursion, false,
                                         flat_set<account_id_type>(), flat_set<account_id_type>(), pq_sigs,
                                         pq_leg_digest, full_tx_digest, false, &local_pq_verified );
   if( pq_any_verified )
      *pq_any_verified = local_pq_verified;
} FC_CAPTURE_AND_RETHROW( (*this) ) }

} } // graphene::protocol

GRAPHENE_IMPLEMENT_EXTERNAL_SERIALIZATION( graphene::protocol::transaction)
GRAPHENE_IMPLEMENT_EXTERNAL_SERIALIZATION( graphene::protocol::signed_transaction)
GRAPHENE_IMPLEMENT_EXTERNAL_SERIALIZATION( graphene::protocol::precomputable_transaction)
GRAPHENE_IMPLEMENT_EXTERNAL_SERIALIZATION( graphene::protocol::processed_transaction)
