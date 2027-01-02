#pragma once
#include <graphene/protocol/operations.hpp>
#include <graphene/protocol/types.hpp>
#include <graphene/db/object.hpp>
#include <graphene/db/generic_index.hpp>
#include <boost/multi_index_container.hpp>
#include <boost/multi_index/member.hpp>
#include <boost/multi_index/ordered_index.hpp>

namespace graphene { namespace chain {

   struct by_account;

   class registry_object : public abstract_object<registry_object,
                                                   graphene::protocol::implementation_ids,
                                                   19>
   {
      public:
         static const uint8_t space_id = graphene::protocol::implementation_ids; // 2
         static const uint8_t type_id  = 19; // registry_object, see chain/types.hpp GRAPHENE_DEFINE_IDS (2.19.x)

         graphene::protocol::account_id_type account;
         std::vector<char> pq_memo_key;   // BTSKEM public key bytes
         std::string       fingerprint;   // key_id() = SHA-384(tag || data)[:32] per BSIP-151
         std::vector<char> witness_quorum; // JSON-encoded witness quorum signatures

         registry_object() {}
         registry_object( const graphene::protocol::account_id_type& a,
                          const std::vector<char>& pk,
                          const std::string& fp,
                          const std::vector<char>& wq )
            : account(a), pq_memo_key(pk), fingerprint(fp), witness_quorum(wq) {}
   };

} } // graphene::chain

FC_REFLECT( graphene::chain::registry_object,
            (account)(pq_memo_key)(fingerprint)(witness_quorum) )

namespace graphene { namespace chain {

   using registry_object_multi_index_type = boost::multi_index_container<
      registry_object,
      indexed_by<
         ordered_unique< tag<by_id>, member< object, object_id_type, &object::id > >,
         ordered_unique< tag<by_account>, member< registry_object, protocol::account_id_type, &registry_object::account > >
      >
   >;

   using registry_index = generic_index< registry_object, registry_object_multi_index_type >;

} } // graphene::chain

MAP_OBJECT_ID_TO_TYPE( graphene::chain::registry_object )