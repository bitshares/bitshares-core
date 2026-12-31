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
#include <graphene/protocol/block.hpp>
#include <graphene/protocol/fee_schedule.hpp>
#include <graphene/protocol/assert.hpp>

#include <graphene/chain/account_object.hpp>
#include <graphene/chain/asset_object.hpp>
#include <graphene/chain/balance_object.hpp>
#include <graphene/chain/committee_member_object.hpp>
#include <graphene/chain/confidential_object.hpp>
#include <graphene/chain/credit_offer_object.hpp>
#include <graphene/chain/custom_authority_object.hpp>
#include <graphene/chain/fba_object.hpp>
#include <graphene/chain/market_object.hpp>
#include <graphene/chain/htlc_object.hpp>
#include <graphene/chain/liquidity_pool_object.hpp>
#include <graphene/chain/proposal_object.hpp>
#include <graphene/chain/samet_fund_object.hpp>
#include <graphene/chain/ticket_object.hpp>
#include <graphene/chain/vesting_balance_object.hpp>
#include <graphene/chain/withdraw_permission_object.hpp>
#include <graphene/chain/witness_object.hpp>
#include <graphene/chain/worker_object.hpp>
#include <graphene/custom_operations/custom_operations_plugin.hpp>

#include <fc/container/zeroed_array.hpp>
#include <fc/crypto/hash160.hpp>
#include <fc/crypto/sha512.hpp>
#include <fc/crypto/sha384.hpp>
#include <fc/io/pq_format.hpp>
#include <graphene/protocol/pq_signature.hpp>
#include <type_traits>

#include <iostream>
#include <utility>

using namespace graphene::chain;
using namespace graphene::custom_operations;

namespace detail_ns {

string remove_tail_if( const string& str, char c, const string& match )
{
   auto last = str.find_last_of( c );
   if( last != std::string::npos )
      if( str.substr( last + 1 ) == match )
         return str.substr( 0, last );
   return str;
}
string remove_namespace_if( const string& str, const string& match )
{
   auto last = str.find( match );
   if( last != std::string::npos )
      return str.substr( match.size()+2 );
   return str;
}


string remove_namespace( string str )
{
   str = remove_tail_if( str, '_', "operation" );
   str = remove_tail_if( str, '_', "t" );
   str = remove_tail_if( str, '_', "object" );
   str = remove_tail_if( str, '_', "type" );
   str = remove_namespace_if( str, "graphene::chain" );
   str = remove_namespace_if( str, "graphene::db" );
   str = remove_namespace_if( str, "std" );
   str = remove_namespace_if( str, "fc" );
   auto pos = str.find( ":" );
   if( pos != str.npos )
      str.replace( pos, 2, "_" );
   return str;
}




template<typename T>
void generate_serializer();
template<typename T>
void register_serializer();


map<string, size_t >                st;
vector<std::function<void()>>       serializers;

bool register_serializer( const string& name, std::function<void()> sr )
{
   if( st.find(name) == st.end() )
   {
      serializers.push_back( sr );
      st[name] = serializers.size() - 1;
      return true;
   }
   return false;
}

// Anonymous static_variant names must be unique across every instantiation.
// The counter lives in a non-template function so all instantiations share it.
inline int next_js_variant_id()
{
   static int counter = 0;
   return ++counter;
}

template<typename T> struct js_name { static std::string name(){ return  remove_namespace(fc::get_typename<T>::name()); }; };
template<typename T, typename Enable = void>
struct js_name { static std::string name(){ return  remove_namespace(fc::get_typename<T>::name()); }; };

/**
 * Every FC_REFLECT_ENUM is packed by fc as a fixed 8-byte integer, whatever underlying type
 * the enum declares -- `enum class x : uint8_t` still goes on the wire as eight bytes. So an
 * enum is not a struct to be emitted, it is an int64 field.
 *
 * This matters more than it looks. A generated binding that wrote one byte here would build
 * a transaction the chain re-serialises differently, and the only symptom is a signature
 * that fails to verify, reported as "Missing Active Authority" -- an error that says nothing
 * whatsoever about serialization.
 */
template<typename T>
struct js_name<T, typename std::enable_if<std::is_enum<T>::value>::type>
{ static std::string name(){ return "int64"; } };

template<typename T, size_t N>
struct js_name<std::array<T,N>>
{
   static std::string name(){ return  "fixed_array "+ fc::to_string(N) + ", " 
                                      + remove_namespace(fc::get_typename<T>::name()); };
};
template<size_t N>   struct js_name<std::array<char,N>>   { static std::string name(){ return  "bytes("+ fc::to_string(N) + ")"; }; };
template<size_t N>   struct js_name<std::array<uint8_t,N>>{ static std::string name(){ return  "bytes("+ fc::to_string(N) + ")"; }; };
template<typename T> struct js_name< fc::optional<T> >    { static std::string name(){ return "optional(" + js_name<T>::name() + ")"; } };
template<>           struct js_name< object_id_type >     { static std::string name(){ return "object_id_type"; } };
template<typename T> struct js_name< fc::flat_set<T> >    { static std::string name(){ return "set(" + js_name<T>::name() + ")"; } };
// Comparator-parameterized flat_set (for example fee_schedule parameters).
template<typename T, typename C> struct js_name< fc::flat_set<T,C> > { static std::string name(){ return "set(" + js_name<T>::name() + ")"; } };
template<typename T> struct js_name< std::shared_ptr<T> > { static std::string name(){ return js_name<T>::name(); } };
template<typename T> struct js_name< std::shared_ptr<const T> > { static std::string name(){ return js_name<T>::name(); } };
template<typename T> struct js_name< std::vector<T> >     { static std::string name(){ return "array(" + js_name<T>::name() + ")"; } };
template<typename T> struct js_name< fc::safe<T> > { static std::string name(){ return js_name<T>::name(); } };

// BTS-PQ-1: pq_gated<T> is transparent in the JS descriptor (the JS
// pq_gated() wrapper chooses legacy or current emission at runtime).
template<typename T> struct js_name< fc::raw::pq_gated<T> > { static std::string name(){ return "pq_gated(" + js_name<T>::name() + ")"; } };
// std::pair is not a native JS serializer type; emit pair(first, second).
template<typename K, typename V> struct js_name< std::pair<K,V> > { static std::string name(){ return "pair(" + js_name<K>::name() + ", " + js_name<V>::name() + ")"; } };
// zero_initialized_array<unsigned char,N> is a fixed N-byte buffer.
template<size_t N> struct js_name< fc::zero_initialized_array<unsigned char,N> > { static std::string name(){ return "bytes(" + fc::to_string(N) + ")"; } };

// PQ value types map onto hand-written JS codecs. They must not be emitted as
// generated Serializer definitions (the JS types themselves own the codec).
template<> struct js_name< graphene::protocol::public_key_type >   { static std::string name(){ return "public_key"; } };
template<> struct js_name< graphene::protocol::pq_public_key_type >{ static std::string name(){ return "public_key_variant"; } };
// signature_type is fc::ecc::compact_signature (a zero_initialized_array of 65
// bytes); the zero_initialized_array specialization above already emits
// bytes(65), so no separate alias specialization is legal here.
template<> struct js_name< graphene::protocol::pq_signature_type > { static std::string name(){ return "signature_variant"; } };
// Wire extensions are a flat set of future_extensions; JS spells it
// set(future_extensions).
template<> struct js_name< graphene::protocol::extensions_type >   { static std::string name(){ return "set(future_extensions)"; } };
// void_t is a zero-byte type; `void` is reserved in JavaScript.
template<> struct js_name< graphene::protocol::void_t >            { static std::string name(){ return "void_value"; } };


template<> struct js_name< std::vector<char> > { static std::string name(){ return "bytes()";     } };
template<> struct js_name<fc::uint160>         { static std::string name(){ return "bytes(20)";   } };
template<> struct js_name<uint16_t>              { static std::string name(){ return "uint16";    } };
template<> struct js_name<graphene::protocol::pq_kem_key_type> { static std::string name(){ return "pq_kem_key_type"; } };
template<> struct js_name<graphene::protocol::pq_key_hash_type>{ static std::string name(){ return "bytes(20)";   } };
template<> struct js_name<fc::hash160>         { static std::string name(){ return "bytes(20)";   } };
template<> struct js_name<fc::sha512>          { static std::string name(){ return "bytes(64)";   } };
template<> struct js_name<fc::sha1>            { static std::string name(){ return "bytes(20)";   } };
template<> struct js_name<fc::sha224>          { static std::string name(){ return "bytes(28)";   } };
template<> struct js_name<fc::sha256>          { static std::string name(){ return "bytes(32)";   } };
template<> struct js_name<fc::sha384>          { static std::string name(){ return "bytes(48)";   } };
template<> struct js_name<fc::unsigned_int>    { static std::string name(){ return "varuint64";  } };
template<> struct js_name< vote_id_type >      { static std::string name(){ return "vote_id";    } };
template<> struct js_name< time_point_sec >    { static std::string name(){ return "time_point_sec"; } };

template<uint8_t S, uint8_t T>
struct js_name<graphene::protocol::object_id<S,T> >
{
   static std::string name(){
      // object_downcast is specialized on const object_id& so use the same
      // form here; passing the bare type yields the generic "object" name.
      return "protocol_id_type(\"" +
             remove_namespace(fc::get_typename<object_downcast_t<const graphene::protocol::object_id<S,T>&>>::name()) + "\")";
   };
};


template<typename T> struct js_name< std::set<T> > { static std::string name(){ return "set " + js_name<T>::name(); } };

template<typename K, typename V>
struct js_name< std::map<K,V> > { static std::string name(){ return "map(" + js_name<K>::name() + ", " + js_name<V>::name() +")"; } };

template<typename K, typename V>
struct js_name< fc::flat_map<K,V> > { static std::string name(){ return "map(" + js_name<K>::name() + ", " + js_name<V>::name() +")"; } };


template<typename... T> struct js_sv_name;

template<typename A> struct js_sv_name<A>
{ static std::string name(){ return  "\n    " + js_name<A>::name(); } };

template<typename A, typename... T>
struct js_sv_name<A,T...> { static std::string name(){ return  "\n    " + js_name<A>::name() +"," + js_sv_name<T...>::name(); } };

template<typename... T>
struct js_name< fc::static_variant<T...> >
{
   static std::string name( std::string n = ""){
      static std::string stored;
      if( !n.empty() )
         stored = n;
      if( stored.empty() )
      {
         // Anonymous variants still need a valid JS variable name.
         stored = "static_variant_" + std::to_string( next_js_variant_id() );
      }
      return stored;
   }
};
template<>
struct js_name< fc::static_variant<> >
{
   static std::string name( std::string n = ""){
      static std::string stored;
      if( !n.empty() )
         stored = n;
      if( stored.empty() )
      {
         stored = "static_variant_empty_" + std::to_string( next_js_variant_id() );
      }
      return stored;
   }
};



template<typename T, bool reflected = fc::reflector<T>::is_defined::value>
struct serializer;


struct register_type_visitor
{
   typedef void result_type;

   template<typename Type>
   result_type operator()( const Type& op )const { serializer<Type>::init(); }
};

class register_member_visitor;

struct serialize_type_visitor
{
   typedef void result_type;

   int t = 0;
   serialize_type_visitor(int _t ):t(_t){}

   template<typename Type>
   result_type operator()( const Type& op )const
   {
      std::cout << "    " <<remove_namespace( fc::get_typename<Type>::name() )  <<": "<<t<<"\n";
   }
};


class serialize_member_visitor
{
   public:
      template<typename Member, class Class, Member (Class::*member)>
      void operator()( const char* name )const
      {
         std::cout << "    " << name <<": " << js_name<Member>::name() <<",\n";
      }
};

template<typename T>
struct serializer<T,false>
{
   static_assert( !fc::reflector<T>::is_defined::value, "invalid template arguments" );
   static void init()
   {}

   static void generate()
   {}
};

template<typename T, size_t N>
struct serializer<std::array<T,N>,false>
{
   static void init() { serializer<T>::init(); }
   static void generate() {}
};
template<typename T>
struct serializer<std::vector<T>,false>
{
   static void init() { serializer<T>::init(); }
   static void generate() {}
};

// Comparator-parameterized flat_set only needs its element type registered.
template<typename T, typename C>
struct serializer<fc::flat_set<T,C>,false>
{
   static void init() { serializer<T>::init(); }
   static void generate() {}
};

// shared_ptr<T> serializes as T on the wire.
template<typename T>
struct serializer<std::shared_ptr<T>,false>
{
   static void init() { serializer<T>::init(); }
   static void generate() {}
};
template<typename T>
struct serializer<std::shared_ptr<const T>,false>
{
   static void init() { serializer<T>::init(); }
   static void generate() {}
};

template<>
struct serializer<std::vector<operation>,false>
{
   static void init() { }
   static void generate() {}
};

template<>
struct serializer<object_id_type,true>
{
   static void init() {}

   static void generate() {}
};
template<>
struct serializer<uint64_t,false>
{
   static void init() {}
   static void generate() {}
};
template<> struct serializer<vote_id_type,false> { static void init() {} static void generate() {} };
#ifdef __APPLE__
// on mac, size_t is a distinct type from uint64_t or uint32_t and needs a separate specialization
template<> struct serializer<size_t,false> { static void init() {} static void generate() {} };
#endif
template<> struct serializer<int64_t,false> { static void init() {} static void generate() {} };
template<> struct serializer<int64_t,true> { static void init() {} static void generate() {} };

template<typename T>
struct serializer<fc::optional<T>,false>
{
   static void init() { serializer<T>::init(); }
   static void generate(){}
};

// BTS-PQ-1: pq_gated<T> has a delegating reflector, so the reflected
// serializer branch is selected. Only the inner type needs registering; the
// JS pq_gated() wrapper owns emission.
template<typename T>
struct serializer<fc::raw::pq_gated<T>,true>
{
   static void init() { serializer<T>::init(); }
   static void generate() {}
};
template<typename T>
struct serializer<fc::raw::pq_gated<T>,false>
{
   static void init() { serializer<T>::init(); }
   static void generate() {}
};

// std::pair is encoded as first then second; register both members.
template<typename K, typename V>
struct serializer<std::pair<K,V>,false>
{
   static void init() { serializer<K>::init(); serializer<V>::init(); }
   static void generate() {}
};

// zero_initialized_array<unsigned char,N> is emitted as bytes(N).
template<size_t N>
struct serializer<fc::zero_initialized_array<unsigned char,N>,false>
{
   static void init() {}
   static void generate() {}
};

// PQ value types and extensions are provided by the JS serializer core.
template<> struct serializer<graphene::protocol::public_key_type,true>    { static void init() {} static void generate() {} };
template<> struct serializer<graphene::protocol::pq_public_key_type,true> { static void init() {} static void generate() {} };
template<> struct serializer<graphene::protocol::pq_signature_type,true>  { static void init() {} static void generate() {} };
template<> struct serializer<graphene::protocol::extensions_type,false>   { static void init() {} static void generate() {} };
// vote_id is a hand-written JS primitive (types.vote_id).
template<> struct serializer<graphene::protocol::vote_id_type,true>       { static void init() {} static void generate() {} };

template<uint8_t SpaceID, uint8_t TypeID>
struct serializer< graphene::db::object_id<SpaceID,TypeID> ,true>
{
   static void init() {}
   static void generate() {}
};

template<typename... T>
struct serializer< fc::static_variant<T...>, false >
{
   static void init()
   {
      static bool init = false;
      if( !init )
      {
         init = true;
         fc::static_variant<T...> var;
         for( size_t i = 0; i < var.count(); ++i )
         {
            var.set_which(i);
            var.visit( register_type_visitor() );
         }
         register_serializer( js_name<fc::static_variant<T...>>::name(), [=](){ generate(); } );
      }
   }

   static void generate()
   {
      std::cout << "var " <<  js_name<fc::static_variant<T...>>::name() << " = static_variant([" + js_sv_name<T...>::name() + "\n]);\n\n";
   }
};
template<>
struct serializer< fc::static_variant<>, false >
{
   static void init()
   {
      static bool init = false;
      if( !init )
      {
         init = true;
         fc::static_variant<> var;
         register_serializer( js_name<fc::static_variant<>>::name(), [=](){ generate(); } );
      }
   }

   static void generate()
   {
      std::cout <<  js_name<fc::static_variant<>>::name() << " = static_variant([]);\n\n";
   }
};


class register_member_visitor
{
   public:
      template<typename Member, class Class, Member (Class::*member)>
      void operator()( const char* name )const
      {
         serializer<Member>::init();
      }
};

template<typename T, bool reflected>
struct serializer
{
   static_assert( fc::reflector<T>::is_defined::value, "invalid template arguments" );

   static void init() { init_impl( std::is_enum<T>() ); }

   /// Enum: nothing to register. It renders as int64 wherever it is used as a member, and
   /// there is no separate Serializer to emit for it.
   static void init_impl( std::true_type ) {}

   static void init_impl( std::false_type )
   {
      auto name = js_name<T>::name();
      if( st.find(name) == st.end() )
      {
         fc::reflector<T>::visit( register_member_visitor() );
         register_serializer( name, [=](){ generate(); } );
      }
   }

   static void generate()
   {
      auto name = remove_namespace( js_name<T>::name() );
      if( name == "int64" ) return;
      std::cout << "export const " << name
                << " = new Serializer("
                << "\"" + name + "\", {\n";
      fc::reflector<T>::visit( serialize_member_visitor() );
      std::cout <<"});\n\n";
   }
};

} // namespace detail_ns

int main( int argc, char** argv )
{
   try {
    operation op;

    std::cout << "ChainTypes.operations=\n";
    for( size_t i = 0; i < op.count(); ++i )
    {
       op.set_which(i);
       op.visit( detail_ns::serialize_type_visitor(i) );
    }
    std::cout << "\n";

    detail_ns::js_name<fee_parameters>::name("fee_parameters");
    detail_ns::js_name<operation>::name("operation");
    detail_ns::js_name<operation_result>::name("operation_result");
    detail_ns::js_name<future_extensions>::name("future_extensions");
    detail_ns::js_name<worker_initializer>::name("worker_initializer");
    detail_ns::js_name<graphene::protocol::predicate>::name("predicate");
    detail_ns::js_name<graphene::protocol::limit_order_auto_action>::name("limit_order_auto_action");
    detail_ns::js_name<vesting_policy_initializer>::name("vesting_policy_initializer");
    detail_ns::serializer<fee_parameters>::init();
    detail_ns::serializer<fee_schedule>::init();
    detail_ns::serializer<signed_block>::init();
    detail_ns::serializer<block_header>::init();
    detail_ns::serializer<signed_block_header>::init();
    detail_ns::serializer<operation>::init();
    detail_ns::serializer<transaction>::init();
    detail_ns::serializer<signed_transaction>::init();
    detail_ns::serializer<account_storage_map>::init();

    for( const auto& gen : detail_ns::serializers )
       gen();

  } catch ( const fc::exception& e ){ edump((e.to_detail_string())); }
   return 0;
}
