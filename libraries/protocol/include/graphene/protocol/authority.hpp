#pragma once
#include <graphene/protocol/types.hpp>
#include <graphene/protocol/address.hpp>
#include <fc/io/pq_format.hpp>

namespace graphene { namespace protocol {

   /**
    *  @class authority
    *  @brief Identifies a weighted set of keys and accounts that must approve operations.
    *
    *  Upstream-compatible wire format:
    *   - weight_threshold is uint32_t, map values are uint16_t (weight_type).
    *   - pq_key_auths is appended as fc::raw::pq_gated< flat_map< pq_public_key_type, weight_type > >
    *     which emits zero bytes under legacy pq_format.
    */
   struct authority
   {
      authority(){}
      template<class ...Args>
      authority(uint32_t threshhold, Args... auths)
         : weight_threshold(threshhold)
      {
         add_authorities(auths...);
      }

      enum classification
      {
         /** the key that is authorized to change owner, active, and voting keys */
         owner  = 0,
         /** the key that is able to perform normal operations */
         active = 1,
         key    = 2
      };

      void add_authority( const public_key_type& k, weight_type w )
      {
         key_auths[k] = w;
      }
      void add_authority( const address& k, weight_type w )
      {
         address_auths[k] = w;
      }
      void add_authority( const pq_public_key_type& k, weight_type w )
      {
         pq_key_auths.value[k] = w;
      }
      void add_authority( account_id_type k, weight_type w )
      {
         account_auths[k] = w;
      }

      /// weight_threshold is a public member (accessed directly, not via accessor)
      void set_weight_threshold(uint32_t w) { weight_threshold = w; }

      bool is_impossible()const
      {
         uint64_t auth_weights = 0;
         for( const auto& item : account_auths ) auth_weights += item.second;
         for( const auto& item : key_auths ) auth_weights += item.second;
         for( const auto& item : address_auths ) auth_weights += item.second;
         for( const auto& item : pq_key_auths.value ) auth_weights += item.second;
         return auth_weights < weight_threshold;
      }

      void add_authorities()
      {
         // Base case: no more authorities to add
      }

      template<typename AuthType>
      void add_authorities(AuthType k, weight_type w)
      {
         add_authority(k, w);
      }
      template<typename AuthType, class ...Args>
      void add_authorities(AuthType k, weight_type w, Args... auths)
      {
         add_authority(k, w);
         add_authorities(auths...);
      }

      vector<public_key_type> get_keys() const
      {
         vector<public_key_type> result;
         result.reserve( key_auths.size() );
         for( const auto& k : key_auths )
            result.push_back(k.first);
         return result;
      }
      vector<address> get_addresses() const
      {
         vector<address> result;
         result.reserve( address_auths.size() );
         for( const auto& k : address_auths )
            result.push_back(k.first);
         return result;
      }

      friend bool operator == ( const authority& a, const authority& b )
      {
         return (a.weight_threshold == b.weight_threshold) &&
                (a.account_auths == b.account_auths) &&
                (a.key_auths == b.key_auths) &&
                (a.address_auths == b.address_auths) &&
                (a.pq_key_auths.value == b.pq_key_auths.value) &&
                (a.commitment_mode == b.commitment_mode) &&
                (a.commitment == b.commitment) &&
                (a.reveal_key == b.reveal_key) &&
                (a.commitment_ref == b.commitment_ref);
      }
      friend bool operator!= ( const authority& a, const authority& b ) { return !(a==b); }
      uint32_t num_auths()const { return account_auths.size() + key_auths.size() + address_auths.size() + pq_key_auths.value.size(); }
      void     clear()
      {
         account_auths.clear();
         key_auths.clear();
         address_auths.clear();
         pq_key_auths.value.clear();
         commitment_mode = 0;
         commitment.reset();
         reveal_key.reset();
         commitment_ref.reset();
         weight_threshold = 0;
      }

      static authority null_authority()
      {
         return authority( 1, GRAPHENE_NULL_ACCOUNT, 1 );
      }

      // Upstream-compatible fields — serialized in both legacy and PQ formats.
      // pq_key_auths is gated: zero bytes under legacy pq_format.
      uint32_t                              weight_threshold = 0;
      flat_map<account_id_type,weight_type>    account_auths;
      flat_map<public_key_type,weight_type>    key_auths;
      flat_map<address,weight_type>            address_auths;
      /** Post-quantum key authorities (gated: zero bytes in legacy format). */
      fc::raw::pq_gated< flat_map< pq_public_key_type, weight_type > > pq_key_auths;

      /** Commitment-mode fields (BSIP-152, gated: zero bytes in legacy format).
       *  commitment_mode: 0=none, 1=commitment, 2=reveal.
       *  commitment: hash commitment to a future authority.
       *  reveal_key: revealed classical public key when opening a commitment.
       *  commitment_ref: reference to a prior commitment being opened.
       *  Evaluator enforcement of commitment-mode rules is deferred to the
       *  chain layer (G21-CORE-CHAIN-EVAL). */
      fc::raw::pq_gated< uint8_t >                                      commitment_mode = 0;
      fc::raw::pq_gated< optional< fc::sha256 > >                       commitment;
      fc::raw::pq_gated< optional< public_key_type > >                  reveal_key;
      fc::raw::pq_gated< optional< fc::sha256 > >                       commitment_ref;
   };

   /**
    *  Add all account members of the given authority to the given flat_set.
    */
   void add_authority_accounts(
      flat_set<account_id_type>& result,
      const authority& a
      );

} } // namespace graphene::protocol

//------------------------------------------------------------------------------
// Custom serialization for authority with single upstream-compatible wire format.
// pq_key_auths is gated: zero bytes under legacy pq_format.
//------------------------------------------------------------------------------
namespace fc { namespace raw {

   template<typename Stream>
   inline void pack( Stream& s, const graphene::protocol::authority& v, uint32_t _max_depth = FC_PACK_MAX_DEPTH )
   {
      FC_ASSERT( _max_depth > 0 );
      fc::raw::pack( s, v.weight_threshold, _max_depth );
      fc::raw::pack( s, v.account_auths, _max_depth );
      fc::raw::pack( s, v.key_auths, _max_depth );
      fc::raw::pack( s, v.address_auths, _max_depth );
      fc::raw::pack( s, v.pq_key_auths, _max_depth );
      fc::raw::pack( s, v.commitment_mode, _max_depth );
      fc::raw::pack( s, v.commitment, _max_depth );
      fc::raw::pack( s, v.reveal_key, _max_depth );
      fc::raw::pack( s, v.commitment_ref, _max_depth );
   }

   template<typename Stream>
   inline void unpack( Stream& s, graphene::protocol::authority& v, uint32_t _max_depth = FC_PACK_MAX_DEPTH )
   {
      FC_ASSERT( _max_depth > 0 );
      fc::raw::unpack( s, v.weight_threshold, _max_depth );
      fc::raw::unpack( s, v.account_auths, _max_depth );
      fc::raw::unpack( s, v.key_auths, _max_depth );
      fc::raw::unpack( s, v.address_auths, _max_depth );
      fc::raw::unpack( s, v.pq_key_auths, _max_depth );
      fc::raw::unpack( s, v.commitment_mode, _max_depth );
      fc::raw::unpack( s, v.commitment, _max_depth );
      fc::raw::unpack( s, v.reveal_key, _max_depth );
      fc::raw::unpack( s, v.commitment_ref, _max_depth );
   }

   // The reflected dispatch (detail::if_reflected -> detail::if_enum) would
   // otherwise serialize the canonical fields only, ignoring the legacy format
   // switch. Route the reflected path through this single codec so an
   // authority nested inside an operation, optional or static_variant keeps the
   // same bytes as a top-level authority.
   namespace detail {
      template<>
      struct if_enum<graphene::protocol::authority, void>
      {
         template<typename Stream>
         static void pack( Stream& s, const graphene::protocol::authority& v, uint32_t _max_depth )
         {
            fc::raw::pack( s, v, _max_depth );
         }
         template<typename Stream>
         static void unpack( Stream& s, graphene::protocol::authority& v, uint32_t _max_depth )
         {
            fc::raw::unpack( s, v, _max_depth );
         }
      };
   }

   inline size_t pack_size( const graphene::protocol::authority& v )
   {
      return fc::raw::pack_size( v.weight_threshold ) +
             fc::raw::pack_size( v.account_auths ) +
             fc::raw::pack_size( v.key_auths ) +
             fc::raw::pack_size( v.address_auths ) +
             fc::raw::pack_size( v.pq_key_auths ) +
             fc::raw::pack_size( v.commitment_mode ) +
             fc::raw::pack_size( v.commitment ) +
             fc::raw::pack_size( v.reveal_key ) +
             fc::raw::pack_size( v.commitment_ref );
   }

} } // namespace fc::raw

FC_REFLECT( graphene::protocol::authority,
    (weight_threshold)(account_auths)(key_auths)(address_auths)(pq_key_auths)
    (commitment_mode)(commitment)(reveal_key)(commitment_ref)
)
FC_REFLECT_ENUM( graphene::protocol::authority::classification, (owner)(active)(key) )
