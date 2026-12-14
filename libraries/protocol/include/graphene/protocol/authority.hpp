#pragma once
#include <graphene/protocol/types.hpp>
#include <graphene/protocol/address.hpp>
#include <fc/io/pq_format.hpp>

namespace graphene { namespace protocol {

   /**
    *  @class authority
    *  @brief Identifies a weighted set of keys and accounts that must approve operations.
    *
    *  Dual wire format:
    *   - Legacy (pq_format == legacy): weight_threshold is uint16_t, map values are uint16_t.
    *   - PQ (pq_format == current): weight_threshold is uint64_t, map values are uint64_t,
    *     plus pq_key_auths present.
    *
    *  Canonical fields use uint64_t. Legacy fields are kept for replay compatibility.
    *  On load from legacy format, legacy_to_canonical() is called.
    *  On save to legacy format, canonical_to_legacy() truncates at UINT16_MAX.
    */
   struct authority
   {
      authority(){}
      template<class ...Args>
      authority(uint32_t threshhold, Args... auths)
         : _weight_threshold(threshhold)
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
         key_auths[k] = static_cast<uint64_t>(w);
      }
      void add_authority( const address& k, weight_type w )
      {
         address_auths[k] = static_cast<uint64_t>(w);
      }
      void add_authority( const pq_public_key_type& k, weight_type w )
      {
         pq_key_auths.value[k] = static_cast<uint64_t>(w);
      }
      void add_authority( account_id_type k, weight_type w )
      {
         account_auths[k] = static_cast<uint64_t>(w);
      }

      /// Canonical weight_threshold accessor (reads canonical if set, else legacy)
      uint64_t weight_threshold() const
      {
         return _weight_threshold ? _weight_threshold : weight_threshold_legacy;
      }
      void set_weight_threshold(uint64_t w) { _weight_threshold = w; }

      bool is_impossible()const
      {
         uint64_t auth_weights = 0;
         for( const auto& item : account_auths ) auth_weights += item.second;
         for( const auto& item : key_auths ) auth_weights += item.second;
         for( const auto& item : address_auths ) auth_weights += item.second;
         for( const auto& item : pq_key_auths.value ) auth_weights += item.second;
         return auth_weights < weight_threshold();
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
         return (a.weight_threshold() == b.weight_threshold()) &&
                (a.account_auths == b.account_auths) &&
                (a.key_auths == b.key_auths) &&
                (a.address_auths == b.address_auths) &&
                (a.pq_key_auths.value == b.pq_key_auths.value);
      }
      friend bool operator!= ( const authority& a, const authority& b ) { return !(a==b); }
      uint32_t num_auths()const { return account_auths.size() + key_auths.size() + address_auths.size() + pq_key_auths.value.size(); }
      void     clear()
      {
         account_auths.clear();
         key_auths.clear();
         address_auths.clear();
         pq_key_auths.value.clear();
         _weight_threshold = 0;
         weight_threshold_legacy = 0;
         account_auths_legacy.clear();
         key_auths_legacy.clear();
         address_auths_legacy.clear();
      }

      static authority null_authority()
      {
         return authority( 1, GRAPHENE_NULL_ACCOUNT, 1 );
      }

      // Canonical (PQ format) fields — serialized when pq_format == current
      uint64_t                              _weight_threshold = 0;
      flat_map<account_id_type,uint64_t>    account_auths;
      flat_map<public_key_type,uint64_t>    key_auths;
      flat_map<address,uint64_t>            address_auths;
      /** Post-quantum key authorities (gated: zero bytes in legacy format). */
      fc::raw::pq_gated< flat_map< pq_public_key_type, weight_type > > pq_key_auths;

      // Legacy fields — serialized when pq_format == legacy (for replay compatibility)
      uint16_t                              weight_threshold_legacy = 0;
      flat_map<account_id_type,uint16_t>    account_auths_legacy;
      flat_map<public_key_type,uint16_t>    key_auths_legacy;
      flat_map<address,uint16_t>            address_auths_legacy;

      /// Migrate legacy fields to canonical fields (called on legacy block replay)
      void legacy_to_canonical()
      {
         _weight_threshold = weight_threshold_legacy;
         for( const auto& kv : account_auths_legacy ) account_auths[kv.first] = kv.second;
         for( const auto& kv : key_auths_legacy ) key_auths[kv.first] = kv.second;
         for( const auto& kv : address_auths_legacy ) address_auths[kv.first] = kv.second;
         account_auths_legacy.clear();
         key_auths_legacy.clear();
         address_auths_legacy.clear();
      }

      /// Migrate canonical fields to legacy fields (called on legacy format save).
      /// Truncates weights to 16 bits; pq_key_auths are LOST (intentional).
      void canonical_to_legacy()
      {
         weight_threshold_legacy = static_cast<uint16_t>(std::min<uint64_t>(_weight_threshold, UINT16_MAX));
         for( const auto& kv : account_auths ) account_auths_legacy[kv.first] = static_cast<uint16_t>(std::min<uint64_t>(kv.second, UINT16_MAX));
         for( const auto& kv : key_auths ) key_auths_legacy[kv.first] = static_cast<uint16_t>(std::min<uint64_t>(kv.second, UINT16_MAX));
         for( const auto& kv : address_auths ) address_auths_legacy[kv.first] = static_cast<uint16_t>(std::min<uint64_t>(kv.second, UINT16_MAX));
      }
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
// Custom serialization for authority with dual wire format.
//
// Legacy format:  weight_threshold_legacy(uint16), account_auths_legacy,
//                 key_auths_legacy, address_auths_legacy, pq_key_auths(zero bytes)
// PQ format:     weight_threshold(uint64), account_auths, key_auths,
//                address_auths, pq_key_auths
//------------------------------------------------------------------------------
namespace fc { namespace raw {

   template<typename Stream>
   inline void pack( Stream& s, const graphene::protocol::authority& v, uint32_t _max_depth = FC_PACK_MAX_DEPTH )
   {
      FC_ASSERT( _max_depth > 0 );
      if( fc::raw::get_pq_format() == fc::raw::pq_format::current )
      {
         fc::raw::pack( s, v._weight_threshold, _max_depth );
         fc::raw::pack( s, v.account_auths, _max_depth );
         fc::raw::pack( s, v.key_auths, _max_depth );
         fc::raw::pack( s, v.address_auths, _max_depth );
         fc::raw::pack( s, v.pq_key_auths, _max_depth );
      }
      else
      {
         fc::raw::pack( s, v.weight_threshold_legacy, _max_depth );
         fc::raw::pack( s, v.account_auths_legacy, _max_depth );
         fc::raw::pack( s, v.key_auths_legacy, _max_depth );
         fc::raw::pack( s, v.address_auths_legacy, _max_depth );
         fc::raw::pack( s, v.pq_key_auths, _max_depth ); // zero bytes under legacy
      }
   }

   template<typename Stream>
   inline void unpack( Stream& s, graphene::protocol::authority& v, uint32_t _max_depth = FC_PACK_MAX_DEPTH )
   {
      FC_ASSERT( _max_depth > 0 );
      if( fc::raw::get_pq_format() == fc::raw::pq_format::current )
      {
         fc::raw::unpack( s, v._weight_threshold, _max_depth );
         fc::raw::unpack( s, v.account_auths, _max_depth );
         fc::raw::unpack( s, v.key_auths, _max_depth );
         fc::raw::unpack( s, v.address_auths, _max_depth );
         fc::raw::unpack( s, v.pq_key_auths, _max_depth );
      }
      else
      {
         fc::raw::unpack( s, v.weight_threshold_legacy, _max_depth );
         fc::raw::unpack( s, v.account_auths_legacy, _max_depth );
         fc::raw::unpack( s, v.key_auths_legacy, _max_depth );
         fc::raw::unpack( s, v.address_auths_legacy, _max_depth );
         fc::raw::unpack( s, v.pq_key_auths, _max_depth ); // leaves default under legacy
         v.legacy_to_canonical(); // build canonical view from legacy fields
      }
   }

   // The reflected dispatch (detail::if_reflected -> detail::if_enum) would
   // otherwise serialize the canonical fields only, ignoring the legacy format
   // switch. Route the reflected path through this dual-format codec so an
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
      if( fc::raw::get_pq_format() == fc::raw::pq_format::current )
      {
         return fc::raw::pack_size( v._weight_threshold ) +
                fc::raw::pack_size( v.account_auths ) +
                fc::raw::pack_size( v.key_auths ) +
                fc::raw::pack_size( v.address_auths ) +
                fc::raw::pack_size( v.pq_key_auths );
      }
      return fc::raw::pack_size( v.weight_threshold_legacy ) +
             fc::raw::pack_size( v.account_auths_legacy ) +
             fc::raw::pack_size( v.key_auths_legacy ) +
             fc::raw::pack_size( v.address_auths_legacy ) +
             0; // pq_key_auths emits zero bytes under legacy
   }

} } // namespace fc::raw

FC_REFLECT( graphene::protocol::authority,
    (_weight_threshold)(account_auths)(key_auths)(address_auths)(pq_key_auths)
)
FC_REFLECT_ENUM( graphene::protocol::authority::classification, (owner)(active)(key) )
