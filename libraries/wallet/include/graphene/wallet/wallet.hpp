/*
 * Copyright (c) 2017 Cryptonomex, Inc., and contributors.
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

#include <fc/optional.hpp>
#include <graphene/chain/htlc_object.hpp>
#include <graphene/app/api.hpp>
#include <graphene/utilities/key_conversion.hpp>
#include "wallet_structs.hpp"

namespace fc
{
   void to_variant( const account_multi_index_type& accts, variant& vo, uint32_t max_depth );
   void from_variant( const variant &var, account_multi_index_type &vo, uint32_t max_depth );
}

namespace graphene { namespace wallet {

/**
 * This class takes a variant and turns it into an object
 * of the given type, with the new operator.
 */
object* create_object( const variant& v );

/**
 * This wallet assumes it is connected to the database server with a high-bandwidth, low-latency connection and
 * performs minimal caching. This API could be provided locally to be used by a web interface.
 */
class wallet_api
{
   public:
      // Variables
      fc::signal<void(bool)> lock_changed;
      std::shared_ptr<detail::wallet_api_impl> my;

      // Methods
      wallet_api( const wallet_data& initial_data, const fc::api<login_api>& rapi );
      virtual ~wallet_api();

      bool copy_wallet_file( const string& destination_filename )const;

      fc::ecc::private_key derive_private_key( const string& prefix_string, uint32_t sequence_number ) const;

      /** Returns info about head block, chain_id, maintenance, participation, current active witnesses and
       * committee members.
       * @returns runtime info about the blockchain
       */
      variant                           info()const;
      /** Returns info such as client version, git version of graphene/fc, version of boost, openssl.
       * @returns compile time info and client and dependencies versions
       */
      variant_object                    about() const;
      /** Returns info about a specified block.
       * @param num height of the block to retrieve
       * @returns info about the block, or null if not found
       */
      optional<signed_block_with_info>    get_block( uint32_t num )const;
      /** Returns the number of accounts registered on the blockchain
       * @returns the number of registered accounts
       */
      uint64_t                          get_account_count()const;
      /** Lists all accounts controlled by this wallet.
       * This returns a list of the full account objects for all accounts whose private keys
       * we possess.
       * @returns a list of account objects
       */
      vector<account_object>            list_my_accounts()const;
      /** Lists all accounts registered in the blockchain.
       * This returns a list of all account names and their account ids, sorted by account name.
       *
       * Use the \c lowerbound and limit parameters to page through the list.  To retrieve all accounts,
       * start by setting \c lowerbound to the empty string \c "", and then each iteration, pass
       * the last account name returned as the \c lowerbound for the next \c list_accounts() call.
       *
       * @param lowerbound the name of the first account to return.  If the named account does not exist,
       *                   the list will start at the account that comes after \c lowerbound
       * @param limit the maximum number of accounts to return (max: 1000)
       * @returns a list of accounts mapping account names to account ids
       */
      map<string, account_id_type, std::less<>> list_accounts( const string& lowerbound, uint32_t limit )const;
      /** List the balances of an account.
       * Each account can have multiple balances, one for each type of asset owned by that
       * account.  The returned list will only contain assets for which the account has a
       * nonzero balance
       * @param account_name_or_id the name or id of the account whose balances you want
       * @returns a list of the given account's balances
       */
      vector<asset>                     list_account_balances( const string& account_name_or_id )const;
      /** Lists all assets registered on the blockchain.
       *
       * To list all assets, pass the empty string \c "" for the lowerbound to start
       * at the beginning of the list, and iterate as necessary.
       *
       * @param lowerbound  the symbol of the first asset to include in the list.
       * @param limit the maximum number of assets to return (max: 100)
       * @returns the list of asset objects, ordered by symbol
       */
      vector<extended_asset_object>     list_assets( const string& lowerbound, uint32_t limit )const;
      /** Returns assets count registered on the blockchain.
       *
       * @returns assets count
       */
      uint64_t get_asset_count()const;

      /** Returns the most recent operations on the named account.
       *
       * This returns a list of operation history objects, which describe activity on the account.
       *
       * @param account_name_or_id the name or id of the account
       * @param limit the number of entries to return (starting from the most recent)
       * @returns a list of \c operation_history_objects
       */
      vector<operation_detail>  get_account_history( const string& account_name_or_id, uint32_t limit )const;

      /** Returns the relative operations on the named account from start number.
       *
       * @param account_name_or_id the name or id of the account
       * @param stop Sequence number of earliest operation.
       * @param limit the number of entries to return
       * @param start  the sequence number where to start looping back throw the history
       * @returns a list of \c operation_history_objects
       */
     vector<operation_detail>  get_relative_account_history( const string& account_name_or_id, uint32_t stop,
                                                             uint32_t limit, uint32_t start )const;

      /**
       * @brief Fetch all objects relevant to the specified account
       * @param name_or_id Must be the name or ID of an account to retrieve
       * @return All info about the specified account
       *
       * This function fetches all relevant objects for the given account. If the string
       * of \c name_or_id cannot be tied to an account, that input will be ignored.
       *
       */
      full_account                      get_full_account( const string& name_or_id )const;

      /**
       * @brief Get OHLCV data of a trading pair in a time range
       * @param symbol symbol or ID of the base asset
       * @param symbol2 symbol or ID of the quote asset
       * @param bucket length of each time bucket in seconds.
       * @param start the start of a time range, E.G. "2018-01-01T00:00:00"
       * @param end the end of the time range
       * @return A list of OHLCV data, in "least recent first" order.
       */
      vector<bucket_object> get_market_history( const string& symbol, const string& symbol2, uint32_t bucket,
                                                const time_point_sec& start, const time_point_sec& end )const;

      /**
       * @brief Fetch all orders relevant to the specified account sorted descendingly by price
       *
       * @param name_or_id  The name or ID of an account to retrieve
       * @param base  Base asset
       * @param quote  Quote asset
       * @param limit  The limitation of items each query can fetch (max: 101)
       * @param ostart_id  Start order id, fetch orders which price are lower than or equal to this order
       * @param ostart_price  Fetch orders with price lower than or equal to this price
       *
       * @return List of orders from \c name_or_id to the corresponding account
       *
       * @note
       * 1. if \c name_or_id cannot be tied to an account, empty result will be returned
       * 2. \c ostart_id and \c ostart_price can be \c null, if so the api will return the "first page" of orders.
       *    if \c ostart_id is specified and valid, its price will be used to do page query preferentially,
       *    otherwise the \c ostart_price will be used
       */
      vector<limit_order_object>        get_account_limit_orders( const string& name_or_id,
                                            const string& base,
                                            const string& quote,
                                            uint32_t limit = 101,
                                            const optional<limit_order_id_type>& ostart_id = {},
                                            const optional<price>& ostart_price = optional<price>() )const;

      /**
       * @brief Get limit orders in a given market
       * @param a symbol or ID of asset being sold
       * @param b symbol or ID of asset being purchased
       * @param limit Maximum number of orders to retrieve
       * @return The limit orders, ordered from least price to greatest
       */
      vector<limit_order_object>        get_limit_orders( const string& a, const string& b, uint32_t limit )const;

      /**
       * @brief Get call orders (aka margin positions) for a given asset
       * @param asset_symbol_or_id symbol or ID of the debt asset
       * @param limit Maximum number of orders to retrieve
       * @return The call orders, ordered from earliest to be called to latest
       */
      vector<call_order_object>         get_call_orders( const string& asset_symbol_or_id, uint32_t limit )const;

      /**
       * @brief Get forced settlement orders in a given asset
       * @param a Symbol or ID of asset being settled
       * @param limit Maximum number of orders to retrieve
       * @return The settle orders, ordered from earliest settlement date to latest
       */
      vector<force_settlement_object>   get_settle_orders( const string& a, uint32_t limit )const;

      /** Returns the collateral_bid object for the given MPA
       *
       * @param asset_symbol_or_id the symbol or id of the asset
       * @param limit the number of entries to return
       * @param start the sequence number where to start looping back throw the history
       * @returns a list of \c collateral_bid_objects
       */
      vector<collateral_bid_object> get_collateral_bids( const string& asset_symbol_or_id, uint32_t limit = 100,
                                                         uint32_t start = 0 )const;

      /** Returns the block chain's slowly-changing settings.
       * This object contains all of the properties of the blockchain that are fixed
       * or that change only once per maintenance interval (daily) such as the
       * current list of witnesses, committee_members, block interval, etc.
       * @see \c get_dynamic_global_properties() for frequently changing properties
       * @returns the global properties
       */
      global_property_object            get_global_properties() const;

      /**
       * Get operations relevant to the specified account filtering by operation type, with transaction id
       *
       * @param account_name_or_id the name or id of the account, whose history shoulde be queried
       * @param operation_types The IDs of the operation we want to get operations in the account
       *                        ( 0 = transfer , 1 = limit order create, ...)
       * @param start the sequence number where to start looping back throw the history
       * @param limit the max number of entries to return (from start number)
       * @returns account_history_operation_detail
       */
      account_history_operation_detail get_account_history_by_operations( const string& account_name_or_id,
                                                                          const flat_set<uint16_t>& operation_types,
                                                                          uint32_t start, uint32_t limit )const;

      /** Returns the block chain's rapidly-changing properties.
       * The returned object contains information that changes every block interval
       * such as the head block number, the next witness, etc.
       * @see \c get_global_properties() for less-frequently changing properties
       * @returns the dynamic global properties
       */
      dynamic_global_property_object    get_dynamic_global_properties() const;

      /** Returns information about the given account.
       *
       * @param account_name_or_id the name or ID of the account to provide information about
       * @returns the public account data stored in the blockchain
       */
      account_object                    get_account( const string& account_name_or_id ) const;

      /** Returns information about the given asset.
       * @param asset_symbol_or_id the symbol or id of the asset in question
       * @returns the information about the asset stored in the block chain
       */
      extended_asset_object             get_asset( const string& asset_symbol_or_id ) const;

      /** Returns the BitAsset-specific data for a given asset.
       * Market-issued assets's behavior are determined both by their "BitAsset Data" and
       * their basic asset data, as returned by \c get_asset().
       * @param asset_symbol_or_id the symbol or id of the BitAsset in question
       * @returns the BitAsset-specific data for this asset
       */
      asset_bitasset_data_object        get_bitasset_data( const string& asset_symbol_or_id )const;

      /**
       * Returns information about the given HTLC object.
       * @param htlc_id the id of the HTLC object.
       * @returns the information about the HTLC object
       */
      optional<variant>                 get_htlc( const htlc_id_type& htlc_id ) const;

      /** Lookup the id of a named account.
       * @param account_name_or_id the name or ID of the account to look up
       * @returns the id of the named account
       */
      account_id_type                   get_account_id( const string& account_name_or_id ) const;

      /** Lookup the name of an account.
       * @param account_name_or_id the name or ID of the account to look up
       * @returns the name of the account
       */
      string                            get_account_name( const string& account_name_or_id ) const
      { return get_account( account_name_or_id ).name; }

      /**
       * Lookup the id of an asset.
       * @param asset_symbol_or_id the symbol or ID of an asset to look up
       * @returns the id of the given asset
       */
      asset_id_type                     get_asset_id( const string& asset_symbol_or_id ) const;

      /**
       * Lookup the symbol of an asset.
       * @param asset_symbol_or_id the symbol or ID of an asset to look up
       * @returns the symbol of the given asset
       */
      string                            get_asset_symbol( const string& asset_symbol_or_id ) const
      { return get_asset( asset_symbol_or_id ).symbol; }

      /**
       * Lookup the symbol of an asset. Synonym of @ref get_asset_symbol.
       * @param asset_symbol_or_id the symbol or ID of an asset to look up
       * @returns the symbol of the given asset
       */
      string                            get_asset_name( const string& asset_symbol_or_id ) const
      { return get_asset_symbol( asset_symbol_or_id ); }

      /**
       * Returns the blockchain object corresponding to the given id.
       *
       * This generic function can be used to retrieve any object from the blockchain
       * that is assigned an ID.  Certain types of objects have specialized convenience
       * functions to return their objects -- e.g., assets have \c get_asset(), accounts
       * have \c get_account(), but this function will work for any object.
       *
       * @param id the id of the object to return
       * @returns the requested object
       */
      variant                           get_object( const object_id_type& id ) const;

      /** Returns the current wallet filename.
       *
       * This is the filename that will be used when automatically saving the wallet.
       *
       * @see set_wallet_filename()
       * @return the wallet filename
       */
      string                            get_wallet_filename() const;

      /**
       * Get the WIF private key corresponding to a public key.  The
       * private key must already be in the wallet.
       * @param pubkey a public key in Base58 format
       * @return the WIF private key
       */
      string                            get_private_key( const public_key_type& pubkey )const;

      /**
       * @ingroup Transaction Builder API
       *
       * Create a new transaction builder.
       * @return handle of the new transaction builder
       */
      transaction_handle_type begin_builder_transaction()const;
      /**
       * @ingroup Transaction Builder API
       *
       * Append a new operation to a transaction builder.
       * @param transaction_handle handle of the transaction builder
       * @param op the operation in JSON format
       */
      void add_operation_to_builder_transaction( transaction_handle_type transaction_handle,
                                                 const operation& op )const;
      /**
       * @ingroup Transaction Builder API
       *
       * Replace an operation in a transaction builder with a new operation.
       * @param handle handle of the transaction builder
       * @param operation_index the index of the old operation in the builder to be replaced
       * @param new_op the new operation in JSON format
       */
      void replace_operation_in_builder_transaction( transaction_handle_type handle,
                                                     uint32_t operation_index,
                                                     const operation& new_op )const;
      /**
       * @ingroup Transaction Builder API
       *
       * Calculate and update fees for the operations in a transaction builder.
       * @param handle handle of the transaction builder
       * @param fee_asset symbol or ID of an asset that to be used to pay fees
       * @return total fees
       */
      asset set_fees_on_builder_transaction( transaction_handle_type handle,
                                             const string& fee_asset = GRAPHENE_SYMBOL )const;
      /**
       * @ingroup Transaction Builder API
       *
       * Show content of a transaction builder.
       * @param handle handle of the transaction builder
       * @return a transaction
       */
      transaction preview_builder_transaction( transaction_handle_type handle )const;
      /**
       * @ingroup Transaction Builder API
       *
       * Sign the transaction in a transaction builder and optionally broadcast to the network.
       * @param transaction_handle handle of the transaction builder
       * @param broadcast whether to broadcast the signed transaction to the network
       * @return a signed transaction
       */
      signed_transaction sign_builder_transaction( transaction_handle_type transaction_handle,
                                                   bool broadcast = true )const;

      /**
       * @ingroup Transaction Builder API
       *
       * Sign the transaction in a transaction builder and optionally broadcast to the network.
       * @param transaction_handle handle of the transaction builder
       * @param signing_keys Keys that must be used when signing the transaction
       * @param broadcast whether to broadcast the signed transaction to the network
       * @return a signed transaction
       */
      signed_transaction sign_builder_transaction2( transaction_handle_type transaction_handle,
                                            const vector<public_key_type>& signing_keys = vector<public_key_type>(),
                                            bool broadcast = true )const;

      /** Broadcast signed transaction
       * @param tx signed transaction
       * @returns the transaction ID along with the signed transaction.
       */
      pair<transaction_id_type,signed_transaction> broadcast_transaction( const signed_transaction& tx )const;

      /**
       * @ingroup Transaction Builder API
       *
       * Create a proposal containing the operations in a transaction builder (create a new proposal_create
       * operation, then replace the transaction builder with the new operation), then sign the transaction
       * and optionally broadcast to the network.
       *
       * Note: this command is buggy because unable to specify proposer. It will be deprecated in a future release.
       *       Please use \c propose_builder_transaction2() instead.
       *
       * @param handle handle of the transaction builder
       * @param expiration when the proposal will expire
       * @param review_period_seconds review period of the proposal in seconds
       * @param broadcast whether to broadcast the signed transaction to the network
       * @return a signed transaction
       */
      signed_transaction propose_builder_transaction(
          transaction_handle_type handle,
          const time_point_sec& expiration = time_point::now() + fc::minutes(1),
          uint32_t review_period_seconds = 0,
          bool broadcast = true
         )const;

      /**
       * @ingroup Transaction Builder API
       *
       * Create a proposal containing the operations in a transaction builder (create a new proposal_create
       * operation, then replace the transaction builder with the new operation), then sign the transaction
       * and optionally broadcast to the network.
       *
       * @param handle handle of the transaction builder
       * @param account_name_or_id name or ID of the account who would pay fees for creating the proposal
       * @param expiration when the proposal will expire
       * @param review_period_seconds review period of the proposal in seconds
       * @param broadcast whether to broadcast the signed transaction to the network
       * @return a signed transaction
       */
      signed_transaction propose_builder_transaction2(
         transaction_handle_type handle,
         const string& account_name_or_id,
         const time_point_sec& expiration = time_point::now() + fc::minutes(1),
         uint32_t review_period_seconds = 0,
         bool broadcast = true
        )const;

      /**
       * @ingroup Transaction Builder API
       *
       * Destroy a transaction builder.
       * @param handle handle of the transaction builder
       */
      void remove_builder_transaction(transaction_handle_type handle)const;

      /** Checks whether the wallet has just been created and has not yet had a password set.
       *
       * Calling \c set_password will transition the wallet to the locked state.
       * @return true if the wallet is new
       * @ingroup Wallet Management
       */
      bool    is_new()const;

      /** Checks whether the wallet is locked (is unable to use its private keys).
       *
       * This state can be changed by calling \c lock() or \c unlock().
       * @return true if the wallet is locked
       * @ingroup Wallet Management
       */
      bool    is_locked()const;

      /** Locks the wallet immediately.
       * @ingroup Wallet Management
       */
      void    lock()const;

      /** Unlocks the wallet.
       *
       * The wallet remain unlocked until the \c lock is called
       * or the program exits.
       *
       * When used in command line, if typed "unlock" without a password followed, the user will be prompted
       * to input a password without echo.
       *
       * @param password the password previously set with \c set_password()
       * @ingroup Wallet Management
       */
      void    unlock( const string& password )const;

      /** Sets a new password on the wallet.
       *
       * The wallet must be either 'new' or 'unlocked' to
       * execute this command.
       *
       * When used in command line, if typed "set_password" without a password followed, the user will be prompted
       * to input a password without echo.
       *
       * @param password a new password
       * @ingroup Wallet Management
       */
      void    set_password( const string& password )const;

      /** Dumps all private keys owned by the wallet.
       *
       * The keys are printed in WIF format.  You can import these keys into another wallet
       * using \c import_key()
       * @returns a map containing the private keys, indexed by their public key
       */
      map<public_key_type, string> dump_private_keys()const;

      /** Returns a list of all commands supported by the wallet API.
       *
       * This lists each command, along with its arguments and return types.
       * For more detailed help on a single command, use \c gethelp()
       *
       * @returns a multi-line string suitable for displaying on a terminal
       */
      string  help()const;

      /** Returns detailed help on a single API command.
       * @param method the name of the API command you want help with
       * @returns a multi-line string suitable for displaying on a terminal
       */
      string  gethelp( const string& method )const;

      /** Loads a specified BitShares wallet.
       *
       * The current wallet is closed before the new wallet is loaded.
       *
       * @warning This does not change the filename that will be used for future
       * wallet writes, so this may cause you to overwrite your original
       * wallet unless you also call \c set_wallet_filename()
       *
       * @param wallet_filename the filename of the wallet JSON file to load.
       *                        If \c wallet_filename is empty, it reloads the
       *                        existing wallet file
       * @returns true if the specified wallet is loaded
       */
      bool    load_wallet_file( const string& wallet_filename = "" )const;

      /** Quit from the wallet.
       *
       * The current wallet will be closed and saved.
       */
      void    quit()const;

      /** Saves the current wallet to the given filename.
       *
       * @warning This does not change the wallet filename that will be used for future
       * writes, so think of this function as 'Save a Copy As...' instead of
       * 'Save As...'.  Use \c set_wallet_filename() to make the filename
       * persist.
       * @param wallet_filename the filename of the new wallet JSON file to create
       *                        or overwrite.  If \c wallet_filename is empty,
       *                        save to the current filename.
       */
      void    save_wallet_file( const string& wallet_filename = "" )const;

      /** Sets the wallet filename used for future writes.
       *
       * This does not trigger a save, it only changes the default filename
       * that will be used the next time a save is triggered.
       *
       * @param wallet_filename the new filename to use for future saves
       */
      void    set_wallet_filename( const string& wallet_filename )const;

      /** Suggests a safe brain key to use for creating your account.
       * \c create_account_with_brain_key() requires you to specify a 'brain key',
       * a long passphrase that provides enough entropy to generate cyrptographic
       * keys.  This function will suggest a suitably random string that should
       * be easy to write down (and, with effort, memorize).
       * @returns a suggested brain_key
       */
      brain_key_info suggest_brain_key()const;

     /**
      * Derive any number of *possible* owner keys from a given brain key.
      *
      * NOTE: These keys may or may not match with the owner keys of any account.
      * This function is merely intended to assist with account or key recovery.
      *
      * @see suggest_brain_key()
      *
      * @param brain_key    Brain key
      * @param number_of_desired_keys  Number of desired keys
      * @return A list of keys that are deterministically derived from the brainkey
      */
     vector<brain_key_info> derive_owner_keys_from_brain_key( const string& brain_key,
                                                              uint32_t number_of_desired_keys = 1 ) const;

     /**
      * Determine whether a textual representation of a public key
      * (in Base-58 format) is *currently* linked
      * to any *registered* (i.e. non-stealth) account on the blockchain
      * @param public_key Public key
      * @return Whether a public key is known
      */
     bool is_public_key_registered( const string& public_key ) const;

      /** Converts a signed_transaction in JSON form to its binary representation.
       *
       * @param tx the transaction to serialize
       * @returns the binary form of the transaction, hex encoded.
       */
      string serialize_transaction( const signed_transaction& tx ) const;

      /** Imports the private key for an existing account.
       *
       * The private key must match either an owner key or an active key for the
       * named account.
       *
       * @see dump_private_keys()
       *
       * @param account_name_or_id the account owning the key
       * @param wif_key the private key in WIF format
       * @returns true if the key was imported
       */
      bool import_key( const string& account_name_or_id, const string& wif_key )const;

      /** Imports accounts from a BitShares 0.x wallet file.
       * Current wallet file must be unlocked to perform the import.
       *
       * @param filename the BitShares 0.x wallet file to import
       * @param password the password to encrypt the BitShares 0.x wallet file
       * @returns a map containing the accounts found and whether imported
       */
      map<string, bool, std::less<>> import_accounts( const string& filename, const string& password )const;

      /** Imports from a BitShares 0.x wallet file, find keys that were bound to a given account name on the
       * BitShares 0.x chain, rebind them to an account name on the 2.0 chain.
       * Current wallet file must be unlocked to perform the import.
       *
       * @param filename the BitShares 0.x wallet file to import
       * @param password the password to encrypt the BitShares 0.x wallet file
       * @param src_account_name name of the account on BitShares 0.x chain
       * @param dest_account_name name of the account on BitShares 2.0 chain,
       *                          can be same or different to \c src_account_name
       * @returns whether the import has succeeded
       */
      bool import_account_keys( const string& filename, const string& password,
                                const string& src_account_name, const string& dest_account_name )const;

      /**
       * This call will construct transaction(s) that will claim all balances controled
       * by wif_keys and deposit them into the given account.
       *
       * @param account_name_or_id name or ID of an account that to claim balances to
       * @param wif_keys private WIF keys of balance objects to claim balances from
       * @param broadcast true to broadcast the transaction on the network
       */
      vector< signed_transaction > import_balance( const string& account_name_or_id, const vector<string>& wif_keys,
                                                   bool broadcast )const;

      /** Transforms a brain key to reduce the chance of errors when re-entering the key from memory.
       *
       * This takes a user-supplied brain key and normalizes it into the form used
       * for generating private keys.  In particular, this upper-cases all ASCII characters
       * and collapses multiple spaces into one.
       * @param s the brain key as supplied by the user
       * @returns the brain key in its normalized form
       */
      string normalize_brain_key( const string& s ) const;

      /** Registers a third party's account on the blockckain.
       *
       * This function is used to register an account for which you do not own the private keys.
       * When acting as a registrar, an end user will generate their own private keys and send
       * you the public keys.  The registrar will use this function to register the account
       * on behalf of the end user.
       *
       * @see create_account_with_brain_key()
       *
       * @param name the name of the account, must be unique on the blockchain.  Shorter names
       *             are more expensive to register. The rules are still in flux, but in general
       *             names of more than 8 characters with at least one digit will be cheap.
       * @param owner the owner key for the new account
       * @param active the active key for the new account
       * @param registrar_account the account which will pay the fee to register the user
       * @param referrer_account the account who is acting as a referrer, and may receive a
       *                         portion of the user's transaction fees.  This can be the
       *                         same as the registrar_account if there is no referrer.
       * @param referrer_percent the percentage (0 - 100) of the new user's transaction fees
       *                         not claimed by the blockchain that will be distributed to the
       *                         referrer, the rest will be sent to the registrar.  Will be
       *                         multiplied by GRAPHENE_1_PERCENT when constructing the transaction.
       * @param broadcast true to broadcast the transaction on the network
       * @returns the signed transaction registering the account
       */
      signed_transaction register_account( const string& name,
                                           const public_key_type& owner,
                                           const public_key_type& active,
                                           const string& registrar_account,
                                           const string& referrer_account,
                                           uint32_t referrer_percent,
                                           bool broadcast = false )const;

      /**
       *  Upgrades an account to prime status.
       *  This makes the account holder a 'lifetime member'.
       *
       * @param account_name_or_id the name or id of the account to upgrade
       * @param broadcast true to broadcast the transaction on the network
       * @returns the signed transaction upgrading the account
       */
      signed_transaction upgrade_account( const string& account_name_or_id, bool broadcast )const;

      /** Creates a new account and registers it on the blockchain.
       *
       * @todo why no referrer_percent here?
       *
       * @see suggest_brain_key()
       * @see register_account()
       *
       * @param brain_key the brain key used for generating the account's private keys
       * @param account_name the name of the account, must be unique on the blockchain.
       *                     Names with only latin letters and at least one vowel are
       *                     premium names and expensive to register.
       *                     Names with only consonants, or at least with a digit, a dot or
       *                     a minus sign are cheap.
       * @param registrar_account the account which will pay the fee to register the user
       * @param referrer_account the account who is acting as a referrer, and may receive a
       *                         portion of the user's transaction fees.  This can be the
       *                         same as the registrar_account if there is no referrer.
       * @param broadcast true to broadcast the transaction on the network
       * @returns the signed transaction registering the account
       */
      signed_transaction create_account_with_brain_key( const string& brain_key,
                                                        const string& account_name,
                                                        const string& registrar_account,
                                                        const string& referrer_account,
                                                        bool broadcast = false )const;

      /** Transfer an amount from one account to another.
       * @param from the name or id of the account sending the funds
       * @param to the name or id of the account receiving the funds
       * @param amount the amount to send (in nominal units -- to send half of a BTS, specify 0.5)
       * @param asset_symbol_or_id the symbol or id of the asset to send
       * @param memo a memo to attach to the transaction.  The memo will be encrypted in the
       *             transaction and readable for the receiver.  There is no length limit
       *             other than the limit imposed by maximum transaction size, but transaction
       *             increase with transaction size
       * @param broadcast true to broadcast the transaction on the network
       * @returns the signed transaction transferring funds
       */
      signed_transaction transfer( const string& from,
                                   const string& to,
                                   const string& amount,
                                   const string& asset_symbol_or_id,
                                   const string& memo,
                                   bool broadcast = false )const;

      /**
       *  This method works just like transfer, except it always broadcasts and
       *  returns the transaction ID (hash) along with the signed transaction.
       * @param from the name or id of the account sending the funds
       * @param to the name or id of the account receiving the funds
       * @param amount the amount to send (in nominal units -- to send half of a BTS, specify 0.5)
       * @param asset_symbol_or_id the symbol or id of the asset to send
       * @param memo a memo to attach to the transaction.  The memo will be encrypted in the
       *             transaction and readable for the receiver.  There is no length limit
       *             other than the limit imposed by maximum transaction size, but transaction
       *             increase with transaction size
       * @returns the transaction ID (hash) along with the signed transaction transferring funds
       */
      pair<transaction_id_type,signed_transaction> transfer2( const string& from,
                                                              const string& to,
                                                              const string& amount,
                                                              const string& asset_symbol_or_id,
                                                              const string& memo ) const {
         auto trx = transfer( from, to, amount, asset_symbol_or_id, memo, true );
         return std::make_pair(trx.id(),trx);
      }


      /**
       *  This method is used to convert a JSON transaction to its transactin ID.
       * @param trx a JSON transaction
       * @return the ID (hash) of the transaction
       */
      transaction_id_type get_transaction_id( const signed_transaction& trx )const { return trx.id(); }


      /** Sign a memo message.
       *
       * @param from the name or id of signing account, or a public key, or a label of a public key
       * @param to the name or id of receiving account, or a public key, or a label of a public key
       * @param memo text to sign
       * @return the signed memo data
       */
      memo_data sign_memo( const string& from, const string& to, const string& memo )const;

      /** Read a memo.
       *
       * @param memo JSON-encoded memo.
       * @returns string with decrypted message.
       */
      string read_memo( const memo_data& memo )const;


      // Post-quantum keys (non-consensus preview), POST_QUANTUM_MIGRATION.md Phase 2.
      // No consensus rule uses them yet: they can be generated, published, used to sign
      // digests and to encrypt off-chain messages, so that integrators can prepare for HF-PQ1.
      // All keys are derived from one master seed that is stored encrypted in the wallet file.
      // Wallet versions older than this one drop the seed when they save the file: export it first.

      /** Create a new random 512-bit post-quantum master seed and store it, encrypted, in the wallet.
       *
       * @param overwrite replace an existing seed (keys derived from it are lost unless it was exported)
       */
      void pq_create_master_seed( bool overwrite )const;

      /** Export the post-quantum master seed as hex. Keep it offline: it controls all post-quantum keys.
       *
       * @return the master seed, hex
       */
      string pq_export_master_seed()const;

      /** Import a post-quantum master seed (32 to 64 bytes, hex).
       *
       * @param seed_hex the master seed, hex
       * @param overwrite replace an existing seed
       */
      void pq_import_master_seed( const string& seed_hex, bool overwrite )const;

      /** Light profile only: derive the master seed from a password with Argon2id (1 GiB, 3 passes).
       *
       * Password-derived keys are allowed only for the ML-DSA-65 active key of a light-profile
       * account (plan section 6.12). Passwords with less than 80 bits of estimated entropy are refused.
       *
       * @param account_name the account name, used as the Argon2id salt
       * @param password a long, random password
       * @param overwrite replace an existing seed
       */
      void pq_use_light_profile( const string& account_name, const string& password, bool overwrite )const;

      /** Derive a post-quantum signing key from the master seed and return its public part.
       *
       * @param scheme ml_dsa_65, ml_dsa_87, slh_dsa_sha2_128s, slh_dsa_sha2_128f, slh_dsa_sha2_192s or slh_dsa_shake_256s
       * @param role a label such as owner, active or witness (a-z, 0-9, '_', '-'; not "recovery")
       * @param index key index, for rotation
       * @return scheme, family, public key and its 33-byte commitment
       */
      pq_key_info pq_get_public_key( fc::pq::scheme scheme, const string& role, uint32_t index )const;

      /** Derive the dual-family key pair (lattice and hash-based) of the algorithm profile for a role:
       * owner: ML-DSA-87 + SLH-DSA-SHA2-192s; witness: ML-DSA-65 + SLH-DSA-SHA2-128f;
       * any other role: ML-DSA-65 + SLH-DSA-SHA2-128s.
       *
       * @param role the role
       * @param index key index
       * @return the two keys
       */
      vector<pq_key_info> pq_get_dual_family_keys( const string& role, uint32_t index )const;

      /** Generate an SLH-DSA-SHAKE-256s recovery key, independent of the master seed.
       * Nothing is stored in the wallet. Preferably run this on an offline computer.
       *
       * @return recovery seed and salt (to write down) and the recovery commitment (to publish later)
       */
      pq_recovery_key_info pq_generate_recovery_key()const;

      /** Sign a 32-byte digest with a derived post-quantum key (hedged signing, empty context).
       *
       * @param scheme the scheme
       * @param role the role
       * @param index key index
       * @param digest the digest, hex
       * @return the signature as "<scheme name>:<hex>"
       */
      fc::pq::signature pq_sign_digest( fc::pq::scheme scheme, const string& role, uint32_t index,
                                        const fc::sha256& digest )const;

      /** Verify a post-quantum signature with both pinned implementations.
       *
       * @param key public key as "<scheme name>:<hex>"
       * @param digest the digest, hex
       * @param signature signature as "<scheme name>:<hex>"
       * @return true if both implementations accept
       */
      bool pq_verify_signature( const fc::pq::public_key& key, const fc::sha256& digest,
                                const fc::pq::signature& signature )const;

      /** Derive a hybrid encryption key (secp256k1-ECDH + ML-KEM-1024) and return its public part.
       *
       * @param role the role, e.g. memo
       * @param index key index
       * @param with_ecdh include the secp256k1-ECDH component (drop it after the ECDSA sunset)
       * @return the serialized public key and its commitment, hex
       */
      pq_hybrid_key_info pq_get_hybrid_public_key( const string& role, uint32_t index, bool with_ecdh )const;

      /** Encrypt an off-chain message to a hybrid public key (AES-256-GCM, bound to this chain id).
       *
       * @param recipient_public_key the recipient's serialized hybrid public key, hex
       * @param message the message
       * @return the sealed message, hex
       */
      string pq_encrypt_message( const string& recipient_public_key, const string& message )const;

      /** Decrypt a message sealed with pq_encrypt_message to one of this wallet's hybrid keys.
       *
       * @param role the role of the recipient key
       * @param index the index of the recipient key
       * @param sealed_message the sealed message, hex
       * @return the message
       */
      string pq_decrypt_message( const string& role, uint32_t index, const string& sealed_message )const;

      /** Set an account's active or owner authority to the dual-family key pair of
       * pq_get_dual_family_keys( role, index ) (2-of-2, one lattice and one hash-based key).
       * Signed with the account's current keys in this wallet. After this, the account signs with
       * v2 transactions only (from HF-PQ1 on).
       *
       * @param account the account name or id
       * @param role "active" or "owner"
       * @param index key index
       * @param broadcast true to broadcast the transaction
       * @return the signed transaction
       */
      signed_transaction pq_set_dual_family_authority( const string& account, const string& role, uint32_t index,
                                                       bool broadcast )const;

      /** Sign a transaction as v2 (BSIP PQ-A) with the dual-family key pair of a role. Sets the
       * reference block and expiration if missing, and adds the post-quantum signature fee of the
       * chain parameters to the first operation's fee (which must be paid in the core asset).
       * With broadcast = false this is offline signing: broadcast the result later with
       * broadcast_transaction_v2.
       *
       * @param tx the transaction (operations with fees set)
       * @param role the role of the keys, e.g. active
       * @param index key index
       * @param broadcast true to broadcast the transaction
       * @return the signed v2 transaction
       */
      signed_transaction_v2 pq_sign_transaction_v2( transaction tx, const string& role, uint32_t index,
                                                    bool broadcast )const;

      /** Like pq_sign_transaction_v2, for a builder transaction (fees set with
       * set_fees_on_builder_transaction).
       *
       * @param handle the builder transaction handle
       * @param role the role of the keys
       * @param index key index
       * @param broadcast true to broadcast the transaction
       * @return the signed v2 transaction
       */
      signed_transaction_v2 pq_sign_builder_transaction_v2( transaction_handle_type handle, const string& role,
                                                            uint32_t index, bool broadcast )const;

      /** Broadcast a v2 transaction signed earlier (e.g. offline).
       *
       * @param tx the signed v2 transaction
       * @return the transaction id
       */
      transaction_id_type broadcast_transaction_v2( const signed_transaction_v2& tx )const;

      /** List the pending (delayed) authority changes of an account (BSIP PQ-C, from HF-PQ1).
       *
       * @param account the name or id of the account
       * @return the pending changes with their effective time and block
       */
      vector<pending_authority_change_object> pq_get_pending_changes( const string& account )const;

      /** Whether the feed producers of a market-issued asset have migrated to post-quantum
       * authorities (plan section 8.6). Producers that have not migrated are frozen by an ECDSA
       * sunset, and their feeds expire. The console prints a warning in that case.
       *
       * @param asset_symbol the symbol or id of a market-issued asset
       * @return each producer with its migration and feed status, and whether the asset would
       *         keep its minimum number of feeds
       */
      pq_feed_readiness pq_get_feed_producer_readiness( const string& asset_symbol )const;

      /** How many active witnesses and committee members are ready for the post-quantum liveness
       * rules (plan section 8.5, BSIP PQ-C section 7).
       *
       * @return the counts
       */
      pq_governance_readiness pq_get_governance_readiness()const;

      /** Set the post-quantum block signing keys of a witness (BSIP PQ-A section 5, from HF-PQ1):
       * ML-DSA-65 and SLH-DSA-SHA2-128f derived from the wallet's master seed with role "witness".
       * Takes effect after the 48 hour delay of BSIP PQ-C. Configure the node first with the
       * lines of pq_get_witness_key_config.
       *
       * @param witness_account the name or id of the witness's account
       * @param index key index
       * @param broadcast true to broadcast the transaction on the network
       * @return the signed transaction
       */
      signed_transaction pq_set_witness_signing_keys( const string& witness_account, uint32_t index,
                                                      bool broadcast );

      /** The witness node configuration for the post-quantum block signing keys: one
       * "pq-private-key = [scheme, seed]" line per key. The seeds are secret.
       *
       * @param index key index (as for pq_set_witness_signing_keys)
       * @return the configuration lines
       */
      vector<string> pq_get_witness_key_config( uint32_t index )const;

      /** Set the hybrid memo key of an account (BSIP PQ-E section 1, from HF-PQ1): ML-KEM-1024,
       * optionally plus secp256k1-ECDH, derived from the wallet's master seed with role "memo".
       * Other account options are kept. Takes effect after the 48 hour delay of BSIP PQ-C.
       * Keys with ECDH are rejected from HF-PQ3 (BSIP PQ-F).
       *
       * @param account the name or id of the account
       * @param index key index
       * @param with_ecdh true to include the secp256k1-ECDH component
       * @param broadcast true to broadcast the transaction on the network
       * @return the signed transaction
       */
      signed_transaction pq_set_memo_key( const string& account, uint32_t index, bool with_ecdh, bool broadcast );

      /** Transfer with a memo encrypted to the recipient's memo_pq_key (memo_data_v2, BSIP PQ-E
       * section 3, from HF-PQ1). Only the recipient can decrypt the memo; the sender cannot.
       *
       * @param from the name or id of the sending account
       * @param to the name or id of the receiving account; it must have a memo_pq_key
       * @param amount the amount to send (in nominal units)
       * @param asset_symbol the symbol or id of the asset to send
       * @param memo the memo text (required)
       * @param broadcast true to broadcast the transaction on the network
       * @return the signed transaction
       */
      signed_transaction pq_transfer( const string& from, const string& to, const string& amount,
                                      const string& asset_symbol, const string& memo, bool broadcast );

      /** Issue an amount of a user-issued asset with a memo v2 (BSIP PQ-E, from HF-PQ1), sealed
       * to the memo_pq_key of the receiving account.
       *
       * @param to_account the name or id of the receiving account; it must have a memo_pq_key
       * @param amount the amount to issue (in nominal units)
       * @param symbol the symbol or id of the asset to issue
       * @param memo the memo text (required)
       * @param broadcast true to broadcast the transaction on the network
       * @return the signed transaction
       */
      signed_transaction pq_issue_asset( const string& to_account, const string& amount, const string& symbol,
                                         const string& memo, bool broadcast );

      /** Create an HTLC with a memo v2 (BSIP PQ-E, from HF-PQ1), sealed to the memo_pq_key of the
       * destination account. Use the hash algorithm SHA256 or SHA3-256 (HTLC v2).
       *
       * @param source the account that funds the HTLC
       * @param destination the account that can redeem it; it must have a memo_pq_key
       * @param amount the amount to lock (in nominal units)
       * @param asset_symbol the symbol or id of the asset
       * @param hash_algorithm SHA256 or SHA3-256
       * @param preimage_hash the hash of the preimage (hex)
       * @param preimage_size the size of the preimage in bytes
       * @param claim_period_seconds how long the destination may redeem it
       * @param memo the memo text (required)
       * @param broadcast true to broadcast the transaction on the network
       * @return the signed transaction
       */
      signed_transaction pq_htlc_create( const string& source, const string& destination, const string& amount,
                                         const string& asset_symbol, const string& hash_algorithm,
                                         const string& preimage_hash, uint32_t preimage_size,
                                         uint32_t claim_period_seconds, const string& memo, bool broadcast );

      /** Decrypt a memo_data_v2 sent to a memo key of this wallet (see pq_set_memo_key).
       *
       * @param memo the memo_v2 object of the transfer operation
       * @param index key index used in pq_set_memo_key
       * @return the memo text
       */
      string pq_read_memo( const memo_data_v2& memo, uint32_t index )const;

      /** Set (or, with an empty string, clear) the recovery key commitment of an account
       * (BSIP PQ-D section 1, from HF-PQ1). This is an owner change: it needs the owner authority
       * and takes effect after the owner change delay (BSIP PQ-C). Use the recovery_commitment of
       * pq_generate_recovery_key; keep the recovery seed and salt offline.
       *
       * @param account the name or id of the account
       * @param commitment the 64-byte commitment in hex, or "" to clear it
       * @param broadcast true to broadcast the transaction on the network
       * @return the signed transaction
       */
      signed_transaction pq_set_recovery_commitment( const string& account, const string& commitment,
                                                     bool broadcast );

      /** Confirm the recovery commitment that the registrar set when the account was created
       * (BSIP PQ-D section 1). Needs the account's own dual-family owner authority.
       *
       * @param account the name or id of the account
       * @param broadcast true to broadcast the transaction on the network
       * @return the signed transaction
       */
      signed_transaction pq_confirm_recovery_commitment( const string& account, bool broadcast );

      /** Start the recovery of an account with its recovery key (BSIP PQ-D section 3, from
       * HF-PQ1). The account must have a confirmed recovery commitment of this key and salt. It is
       * frozen at once; the new authorities take effect after at least 14 days unless the current
       * owner contests. The recovery key is spent either way. Only enter the recovery seed on a
       * computer you trust, and only to recover an account.
       *
       * @param fee_payer account that pays the fee (its single active key must be in this wallet)
       * @param account the account to recover
       * @param recovery_seed the recovery_seed of pq_generate_recovery_key (hex)
       * @param salt the salt of pq_generate_recovery_key (hex)
       * @param new_owner_key the new owner key
       * @param new_active_key the new active key
       * @param broadcast true to broadcast the transaction on the network
       * @return the signed v2 transaction
       */
      signed_transaction_v2 pq_recover_account( const string& fee_payer, const string& account,
                                                string recovery_seed, const string& salt,
                                                const public_key_type& new_owner_key,
                                                const public_key_type& new_active_key, bool broadcast );

      /** Withdraw a pending recovery with the recovery key (BSIP PQ-D section 4): the current owner
       * keeps the account and the recovery key is spent.
       *
       * @param fee_payer account that pays the fee (its single active key must be in this wallet)
       * @param account the account whose recovery is withdrawn
       * @param recovery_seed the recovery_seed of pq_generate_recovery_key (hex)
       * @param salt the salt of pq_generate_recovery_key (hex)
       * @param broadcast true to broadcast the transaction on the network
       * @return the signed v2 transaction
       */
      signed_transaction_v2 pq_withdraw_recovery( const string& fee_payer, const string& account,
                                                  string recovery_seed, const string& salt, bool broadcast );

      /** Contest a pending recovery of an account, or withdraw the contest (BSIP PQ-D section 4).
       * Needs the account's current dual-family owner authority. Contesting stops the recovery
       * until one side withdraws; withdrawing the contest completes the recovery at once.
       *
       * @param account the name or id of the account
       * @param withdraw_contest false to contest, true to withdraw an earlier contest
       * @param broadcast true to broadcast the transaction on the network
       * @return the signed transaction
       */
      signed_transaction pq_contest_recovery( const string& account, bool withdraw_contest, bool broadcast );

      /** Set (or, with an empty list and threshold 0, clear) the guardians of an account (BSIP
       * PQ-D section 5, from HF-PQ1). Guardians can only decide a contested recovery, when
       * @p threshold of them vote for the same outcome. Each guardian needs a dual-family owner
       * authority. This is an owner change (owner authority, owner change delay).
       *
       * @param account the name or id of the account
       * @param threshold number of guardian votes that decide a dispute
       * @param guardians names or ids of the guardian accounts (at most 10)
       * @param broadcast true to broadcast the transaction on the network
       * @return the signed transaction
       */
      signed_transaction pq_set_guardians( const string& account, uint16_t threshold,
                                           const vector<string>& guardians, bool broadcast );

      /** Vote, as a guardian, on a contested recovery (BSIP PQ-D section 5).
       *
       * @param guardian the name or id of the guardian account
       * @param account the account in the dispute freeze
       * @param accept_recovery true: the recovery completes; false: the current owner keeps the account
       * @param broadcast true to broadcast the transaction on the network
       * @return the signed transaction
       */
      signed_transaction pq_resolve_dispute( const string& guardian, const string& account,
                                             bool accept_recovery, bool broadcast );

      /** Use the recovery key on a pending change (BSIP PQ-D sections 2 and 8). cancel = false
       * co-signs a pending owner change, which then takes effect 48 hours after its submission;
       * cancel = true cancels any pending change (for example an operation of a vault account).
       * The recovery key is spent either way: set a new commitment afterwards.
       *
       * @param fee_payer account that pays the fee (its single active key must be in this wallet)
       * @param account the account of the pending change
       * @param change the id of the pending change (1.23.x)
       * @param cancel true to cancel, false to co-sign an owner change
       * @param recovery_seed the recovery_seed of pq_generate_recovery_key (hex)
       * @param salt the salt of pq_generate_recovery_key (hex)
       * @param broadcast true to broadcast the transaction on the network
       * @return the signed v2 transaction
       */
      signed_transaction_v2 pq_recovery_key_pending_change( const string& fee_payer, const string& account,
                                                            pending_authority_change_id_type change, bool cancel,
                                                            string recovery_seed, const string& salt,
                                                            bool broadcast );

      /** Set the sentinels of an account (BSIP PQ-D section 7, from HF-PQ1). Sentinels can cancel
       * pending changes and freeze the account for 7 days (at most twice per 30 days each), but
       * never move funds or change authorities. Adding a sentinel is an owner change; removing
       * sentinels takes 48 hours.
       *
       * @param account the name or id of the account
       * @param sentinels the complete new list of sentinel accounts (at most 10; empty: none)
       * @param broadcast true to broadcast the transaction on the network
       * @return the signed transaction
       */
      signed_transaction pq_set_sentinels( const string& account, const vector<string>& sentinels, bool broadcast );

      /** As a sentinel, cancel a pending change of an account (BSIP PQ-D section 7).
       *
       * @param sentinel the name or id of the sentinel account
       * @param account the account of the pending change
       * @param change the id of the pending change (1.23.x)
       * @param broadcast true to broadcast the transaction on the network
       * @return the signed transaction
       */
      signed_transaction pq_sentinel_cancel( const string& sentinel, const string& account,
                                             pending_authority_change_id_type change, bool broadcast );

      /** As a sentinel, freeze an account for 7 days (BSIP PQ-D section 7).
       *
       * @param sentinel the name or id of the sentinel account
       * @param account the account to freeze
       * @param broadcast true to broadcast the transaction on the network
       * @return the signed transaction
       */
      signed_transaction pq_sentinel_freeze( const string& sentinel, const string& account, bool broadcast );

      /** Confirm a sentinel freeze, so that it does not expire, or lift a confirmed freeze (BSIP
       * PQ-D section 7). Needs the account's dual-family owner authority.
       *
       * @param account the name or id of the frozen account
       * @param lift false to confirm, true to lift a confirmed freeze
       * @param broadcast true to broadcast the transaction on the network
       * @return the signed transaction
       */
      signed_transaction pq_confirm_sentinel_freeze( const string& account, bool lift, bool broadcast );

      /** Make an account a vault, change its delay, or (0) end it (BSIP PQ-D section 8, from
       * HF-PQ1). Every operation authorised by a vault's active authority executes only after the
       * delay; the owner, the recovery key or a sentinel can cancel it meanwhile. This is an
       * owner change.
       *
       * @param account the name or id of the account
       * @param delay the vault delay in seconds (0, or at least 48 hours)
       * @param broadcast true to broadcast the transaction on the network
       * @return the signed transaction
       */
      signed_transaction pq_set_vault( const string& account, uint32_t delay, bool broadcast );

      /** Cancel a pending authority change (BSIP PQ-C). Needs the account's owner key.
       *
       * @param account the name or id of the account
       * @param change the id of the pending change (1.23.x)
       * @param broadcast true to broadcast the transaction on the network
       * @return the signed transaction
       */
      signed_transaction pq_cancel_pending_change( const string& account, pending_authority_change_id_type change,
                                                   bool broadcast );

      /** Sign a message using an account's memo key. The signature is generated as in
       *    https://github.com/xeroc/python-graphenelib/blob/d9634d74/graphenecommon/message.py#L64 .
       *
       * @param signer the name or id of signing account
       * @param message text to sign
       * @return the signed message in an abstract format
       */
      signed_message sign_message( const string& signer, const string& message )const;

      /** Verify a message signed with sign_message using the given account's memo key.
       *
       * @param message the message text
       * @param account the account name of the message
       * @param block the block number of the message
       * @param msg_time the timestamp of the message
       * @param sig the message signature
       * @return true if signature matches
       */
      bool verify_message( const string& message, const string& account, int32_t block, const string& msg_time,
                           const fc::ecc::compact_signature& sig )const;

      /** Verify a message signed with sign_message
       *
       * @param message the signed_message structure containing message, meta data and signature
       * @return true if signature matches
       */
      bool verify_signed_message( const signed_message& message )const;

      /** Verify a message signed with sign_message, in its encapsulated form.
       *
       * @param message the complete encapsulated message string including separators and line feeds
       * @return true if signature matches
       */
      bool verify_encapsulated_message( const string& message )const;

      /** These methods are used for stealth transfers */
      ///@{
      /**
       * This method can be used to set a label for a public key
       *
       * @note No two keys can have the same label.
       * @param key a public key
       * @param label a user-defined string as label
       * @return true if the label was set, otherwise false
       */
      bool                        set_key_label( const public_key_type& key, const string& label )const;

      /**
       * Get label of a public key.
       * @param key a public key
       * @return the label if already set by \c set_key_label(), or an empty string if not set
       */
      string                      get_key_label( const public_key_type& key )const;

      /**
       * Generates a new blind account for the given brain key and assigns it the given label.
       * @param label a label
       * @param brain_key the brain key to be used to generate a new blind account
       * @return the public key of the new account
       */
      public_key_type             create_blind_account( const string& label, const string& brain_key )const;

      /**
       * Return the total balances of all blinded commitments that can be claimed by the
       * given account key or label.
       * @param key_or_label a public key in Base58 format or a label
       * @return the total balances of all blinded commitments that can be claimed by the
       * given account key or label
       */
      vector<asset>                get_blind_balances( const string& key_or_label )const;
      /**
       * Get all blind accounts.
       * @return all blind accounts
       */
      map<string, public_key_type, std::less<>> get_blind_accounts()const;
      /**
       * Get all blind accounts for which this wallet has the private key.
       * @return all blind accounts for which this wallet has the private key
       */
      map<string, public_key_type, std::less<>> get_my_blind_accounts()const;
      /**
       * Get the public key associated with a given label.
       * @param label a label
       * @return the public key associated with the given label
       */
      public_key_type             get_public_key( const string& label )const;
      ///@}

      /**
       * Get all blind receipts to/form a particular account
       * @param key_or_account a public key in Base58 format or an account
       * @return all blind receipts to/form the account
       */
      vector<blind_receipt> blind_history( const string& key_or_account )const;

      /**
       * Given a confirmation receipt, this method will parse it for a blinded balance and confirm
       * that it exists in the blockchain.  If it exists then it will report the amount received and
       * who sent it.
       *
       * @param confirmation_receipt a base58 encoded stealth confirmation
       * @param opt_from if not empty and the sender is a unknown public key,
       *                 then the unknown public key will be given the label \c opt_from
       * @param opt_memo a self-defined label for this transfer to be saved in local wallet file
       * @return a blind receipt
       */
      blind_receipt receive_blind_transfer( const string& confirmation_receipt,
                                            const string& opt_from,
                                            const string& opt_memo )const;

      /**
       * Transfers a public balance from \c from_account_name_or_id to one or more blinded balances using a
       * stealth transfer.
       * @param from_account_name_or_id name or ID of an account to transfer from
       * @param asset_symbol_or_id symbol or ID of the asset to be transferred
       * @param to_amounts map from key or label to amount
       * @param broadcast true to broadcast the transaction on the network
       * @return a blind confirmation
       */
      blind_confirmation transfer_to_blind( const string& from_account_name_or_id,
                                            const string& asset_symbol_or_id,
                                            const vector<pair<string, string>>& to_amounts,
                                            bool broadcast = false )const;

      /**
       * Transfers funds from a set of blinded balances to a public account balance.
       * @param from_blind_account_key_or_label a public key in Base58 format or a label to transfer from
       * @param to_account_name_or_id name or ID of an account to transfer to
       * @param amount the amount to be transferred
       * @param asset_symbol_or_id symbol or ID of the asset to be transferred
       * @param broadcast true to broadcast the transaction on the network
       * @return a blind confirmation
       */
      blind_confirmation transfer_from_blind( const string& from_blind_account_key_or_label,
                                              const string& to_account_name_or_id,
                                              const string& amount,
                                              const string& asset_symbol_or_id,
                                              bool broadcast = false )const;

      /**
       * Transfer from one set of blinded balances to another.
       * @param from_key_or_label a public key in Base58 format or a label to transfer from
       * @param to_key_or_label a public key in Base58 format or a label to transfer to
       * @param amount the amount to be transferred
       * @param symbol_or_id symbol or ID of the asset to be transferred
       * @param broadcast true to broadcast the transaction on the network
       * @return a blind confirmation
       */
      blind_confirmation blind_transfer( const string& from_key_or_label,
                                         const string& to_key_or_label,
                                         const string& amount,
                                         const string& symbol_or_id,
                                         bool broadcast = false )const;

      /** Place a limit order attempting to sell one asset for another.
       *
       * Buying and selling are the same operation on BitShares. If you want to buy BTS
       * with USD, you should sell USD for BTS.
       *
       * The blockchain will attempt to sell the \c symbol_or_id_to_sell for as
       * much \c symbol_or_id_to_receive as possible, as long as the price is at
       * least \c min_to_receive / \c amount_to_sell.
       *
       * In addition to the transaction fees, market fees will apply as specified
       * by the issuer of both the selling asset and the receiving asset as
       * a percentage of the amount exchanged.
       *
       * If either the selling asset or the receiving asset is whitelist
       * restricted, the order will only be created if the seller is on
       * the whitelist of the restricted asset type.
       *
       * Market orders are matched in the order they are included
       * in the block chain.
       *
       * @todo Document default/max expiration time
       *
       * @param seller_account the account providing the asset being sold, and which will
       *                       receive the proceeds of the sale.
       * @param amount_to_sell the amount of the asset being sold to sell (in nominal units)
       * @param symbol_or_id_to_sell the symbol or id of the asset to sell
       * @param min_to_receive the minimum amount you are willing to receive in return for
       *                       selling the entire amount_to_sell
       * @param symbol_or_id_to_receive the symbol or id of the asset you wish to receive
       * @param timeout_sec if the order does not fill immediately, this is the length of
       *                    time the order will remain on the order books before it is
       *                    cancelled and the un-spent funds are returned to the seller's
       *                    account
       * @param fill_or_kill if true, the order will only be included in the blockchain
       *                     if it is filled immediately. if false, an open order will be
       *                     left on the books to fill any amount that cannot be filled
       *                     immediately.
       * @param broadcast true to broadcast the transaction on the network
       * @returns the signed transaction selling the funds
       */
      signed_transaction sell_asset( const string& seller_account,
                                     const string& amount_to_sell,
                                     const string& symbol_or_id_to_sell,
                                     const string& min_to_receive,
                                     const string& symbol_or_id_to_receive,
                                     uint32_t timeout_sec = 0,
                                     bool     fill_or_kill = false,
                                     bool     broadcast = false )const;

      /** Borrow an asset or update the debt/collateral ratio for the loan.
       *
       * This is the first step in shorting an asset.  Call \c sell_asset() to complete the short.
       *
       * @param borrower the name or id of the account associated with the transaction.
       * @param amount_to_borrow the amount of the asset being borrowed.  Make this value
       *                         negative to pay back debt.
       * @param asset_symbol_or_id the symbol or id of the asset being borrowed.
       * @param amount_of_collateral the amount of the backing asset to add to your collateral
       *        position.  Make this negative to claim back some of your collateral.
       *        The backing asset is defined in the \c bitasset_options for the asset being borrowed.
       * @param broadcast true to broadcast the transaction on the network
       * @returns the signed transaction borrowing the asset
       */
      signed_transaction borrow_asset( const string& borrower, const string& amount_to_borrow,
                                       const string& asset_symbol_or_id,
                                       const string& amount_of_collateral, bool broadcast = false )const;

      /** Borrow an asset or update the debt/collateral ratio for the loan, with additional options.
       *
       * This is the first step in shorting an asset.  Call \c sell_asset() to complete the short.
       *
       * @param borrower the name or id of the account associated with the transaction.
       * @param amount_to_borrow the amount of the asset being borrowed.  Make this value
       *                         negative to pay back debt.
       * @param asset_symbol_or_id the symbol or id of the asset being borrowed.
       * @param amount_of_collateral the amount of the backing asset to add to your collateral
       *        position.  Make this negative to claim back some of your collateral.
       *        The backing asset is defined in the \c bitasset_options for the asset being borrowed.
       * @param extensions additional options
       * @param broadcast true to broadcast the transaction on the network
       * @returns the signed transaction borrowing the asset
       */
      signed_transaction borrow_asset_ext( const string& borrower, const string& amount_to_borrow,
                                           const string& asset_symbol_or_id,
                                           const string& amount_of_collateral,
                                           const call_order_update_operation::extensions_type& extensions,
                                           bool broadcast = false )const;

      /** Cancel an existing order
       *
       * @param order_id the id of order to be cancelled
       * @param broadcast true to broadcast the transaction on the network
       * @returns the signed transaction canceling the order
       */
      signed_transaction cancel_order( const limit_order_id_type& order_id, bool broadcast = false ) const;

      /** Creates a new user-issued or market-issued asset.
       *
       * Many options can be changed later using \c update_asset()
       *
       * Right now this function is difficult to use because you must provide raw JSON data
       * structures for the options objects, and those include prices and asset ids.
       *
       * @param issuer the name or id of the account who will pay the fee and become the
       *               issuer of the new asset.  This can be updated later
       * @param symbol the ticker symbol of the new asset
       * @param precision the number of digits of precision to the right of the decimal point,
       *                  must be less than or equal to 12
       * @param common asset options required for all new assets.
       *               Note that core_exchange_rate technically needs to store the asset ID of
       *               this new asset. Since this ID is not known at the time this operation is
       *               created, create this price as though the new asset has instance ID 1, and
       *               the chain will overwrite it with the new asset's ID.
       * @param bitasset_opts options specific to BitAssets.  This may be null unless the
       *               \c market_issued flag is set in common.flags
       * @param broadcast true to broadcast the transaction on the network
       * @returns the signed transaction creating a new asset
       */
      signed_transaction create_asset( const string& issuer,
                                       const string& symbol,
                                       uint8_t precision,
                                       const asset_options& common,
                                       const optional<bitasset_options>& bitasset_opts,
                                       bool broadcast = false )const;

      /** Create the specified amount of the specified asset and credit into the specified account.
       *
       * @param to_account the name or id of the account to receive the new supply
       * @param amount the amount to issue, in nominal units
       * @param symbol_or_id the ticker symbol or id of the asset to issue
       * @param memo a memo to include in the transaction, readable by the recipient
       * @param broadcast true to broadcast the transaction on the network
       * @returns the signed transaction issuing the new supply
       */
      signed_transaction issue_asset( const string& to_account, const string& amount,
                                      const string& symbol_or_id,
                                      const string& memo,
                                      bool broadcast = false )const;

      /** Update the core options on an asset.
       * There are a number of options which all assets in the network use. These options are
       * enumerated in the asset_object::asset_options struct. This command is used to update
       * these options for an existing asset.
       *
       * @note This operation cannot be used to update BitAsset-specific options. For these options,
       * \c update_bitasset() instead.
       *
       * @param symbol_or_id the symbol or id of the asset to update
       * @param new_issuer if changing the asset's issuer, the name or id of the new issuer.
       *                   null if you wish to remain the issuer of the asset
       * @param new_options the new asset_options object, which will entirely replace the existing
       *                    options.
       * @param broadcast true to broadcast the transaction on the network
       * @returns the signed transaction updating the asset
       */
      signed_transaction update_asset( const string& symbol_or_id,
                                       const optional<string>& new_issuer,
                                       const asset_options& new_options,
                                       bool broadcast = false )const;

      /** Update the issuer of an asset
       * Since this call requires the owner authority of the current issuer to sign the transaction,
       * a separated operation is used to change the issuer. This call simplifies the use of this action.
       *
       * @note This operation requires the owner key to be available in the wallet.
       *
       * @param symbol_or_id the symbol or id of the asset to update
       * @param new_issuer if changing the asset's issuer, the name or id of the new issuer.
       * @param broadcast true to broadcast the transaction on the network
       * @returns the signed transaction updating the asset
       */
      signed_transaction update_asset_issuer( const string& symbol_or_id,
                                              const string& new_issuer,
                                              bool broadcast = false )const;

      /** Update the options specific to a BitAsset.
       *
       * BitAssets have some options which are not relevant to other asset types.
       * This operation is used to update those options an an existing BitAsset.
       *
       * @see update_asset()
       *
       * @param symbol_or_id the symbol or id of the asset to update, which must be a market-issued asset
       * @param new_options the new bitasset_options object, which will entirely replace the existing
       *                    options.
       * @param broadcast true to broadcast the transaction on the network
       * @returns the signed transaction updating the bitasset
       */
      signed_transaction update_bitasset( const string& symbol_or_id,
                                          const bitasset_options& new_options,
                                          bool broadcast = false )const;

      /** Update the set of feed-producing accounts for a BitAsset.
       *
       * BitAssets have price feeds selected by taking the median values of recommendations from
       * a set of feed producers.
       * This command is used to specify which accounts may produce feeds for a given BitAsset.
       * @param symbol_or_id the symbol or id of the asset to update
       * @param new_feed_producers a list of account names or ids which are authorized to produce feeds for the asset.
       *                           this list will completely replace the existing list
       * @param broadcast true to broadcast the transaction on the network
       * @returns the signed transaction updating the bitasset's feed producers
       */
      signed_transaction update_asset_feed_producers( const string& symbol_or_id,
                                                      const flat_set<string>& new_feed_producers,
                                                      bool broadcast = false )const;

      /** Publishes a price feed for the named asset.
       *
       * Price feed providers use this command to publish their price feeds for market-issued assets. A price feed is
       * used to tune the market for a particular market-issued asset. For each value in the feed, the median across
       * all committee_member feeds for that asset is calculated and the market for the asset is configured with the
       * median of that value.
       *
       * The feed object in this command contains three prices: a call price limit, a short price limit,
       * and a settlement price.
       * The call limit price is structured as (collateral asset) / (debt asset) and the short limit price is
       * structured as (asset for sale) / (collateral asset).
       * Note that the asset IDs are opposite to eachother, so if we're
       * publishing a feed for USD, the call limit price will be CORE/USD and the short limit price will be USD/CORE.
       * The settlement price may be flipped either direction, as long as it is a ratio between the market-issued
       * asset and its collateral.
       *
       * @param publishing_account the account publishing the price feed
       * @param symbol_or_id the symbol or id of the asset whose feed we're publishing
       * @param feed the price_feed object containing the three prices making up the feed
       * @param broadcast true to broadcast the transaction on the network
       * @returns the signed transaction updating the price feed for the given asset
       */
      signed_transaction publish_asset_feed( const string& publishing_account,
                                             const string& symbol_or_id,
                                             const price_feed& feed,
                                             bool broadcast = false )const;

      /** Pay into the fee pool for the given asset.
       *
       * User-issued assets can optionally have a pool of the core asset which is
       * automatically used to pay transaction fees for any transaction using that
       * asset (using the asset's core exchange rate).
       *
       * This command allows anyone to deposit the core asset into this fee pool.
       *
       * @param from the name or id of the account sending the core asset
       * @param symbol_or_id the symbol or id of the asset whose fee pool you wish to fund
       * @param amount the amount of the core asset to deposit
       * @param broadcast true to broadcast the transaction on the network
       * @returns the signed transaction funding the fee pool
       */
      signed_transaction fund_asset_fee_pool( const string& from,
                                              const string& symbol_or_id,
                                              const string& amount,
                                              bool broadcast = false )const;

      /** Claim funds from the fee pool for the given asset.
       *
       * User-issued assets can optionally have a pool of the core asset which is
       * automatically used to pay transaction fees for any transaction using that
       * asset (using the asset's core exchange rate).
       *
       * This command allows the issuer to withdraw those funds from the fee pool.
       *
       * @param symbol_or_id the symbol or id of the asset whose fee pool you wish to claim
       * @param amount the amount of the core asset to withdraw
       * @param broadcast true to broadcast the transaction on the network
       * @returns the signed transaction claiming from the fee pool
       */
      signed_transaction claim_asset_fee_pool( const string& symbol_or_id,
                                               const string& amount,
                                               bool broadcast = false )const;

      /** Burns an amount of given asset to its reserve pool.
       *
       * This command burns an amount of given asset to reduce the amount in circulation.
       * @note you cannot burn market-issued assets.
       * @param from the account containing the asset you wish to burn
       * @param amount the amount to burn, in nominal units
       * @param symbol_or_id the symbol or id of the asset to burn
       * @param broadcast true to broadcast the transaction on the network
       * @returns the signed transaction burning the asset
       */
      signed_transaction reserve_asset( const string& from,
                                        const string& amount,
                                        const string& symbol_or_id,
                                        bool broadcast = false )const;

      /** Forces a global settling of the given asset (black swan or prediction markets).
       *
       * In order to use this operation, asset_to_settle must have the \c global_settle permission set
       *
       * When this operation is executed all open margin positions are called at the settle price.
       * A pool will be formed containing the collateral got from the margin positions.
       * Users owning an amount of the asset may use \c settle_asset() to claim collateral instantly
       * at the settle price from the pool.
       * If this asset is used as backing for other bitassets, those bitassets will not be affected.
       *
       * @note this operation is used only by the asset issuer.
       *
       * @param symbol_or_id the symbol or id of the asset to globally settle
       * @param settle_price the price at which to settle
       * @param broadcast true to broadcast the transaction on the network
       * @returns the signed transaction settling the named asset
       */
      signed_transaction global_settle_asset( const string& symbol_or_id,
                                              const price& settle_price,
                                              bool broadcast = false )const;

      /** Schedules a market-issued asset for automatic settlement.
       *
       * Holders of market-issued assests may request a forced settlement for some amount of their asset.
       * This means that the specified sum will be locked by the chain and held for the settlement period,
       * after which time the chain will
       * choose a margin posision holder and buy the settled asset using the margin's collateral.
       * The price of this sale
       * will be based on the feed price for the market-issued asset being settled.
       * The exact settlement price will be the
       * feed price at the time of settlement with an offset in favor of the margin position, where the offset is a
       * blockchain parameter set in the asset's bitasset options.
       *
       * @param account_to_settle the name or id of the account owning the asset
       * @param amount_to_settle the amount of the asset to schedule for settlement
       * @param symbol_or_id the symbol or id of the asset to settle
       * @param broadcast true to broadcast the transaction on the network
       * @returns the signed transaction settling the named asset
       */
      signed_transaction settle_asset( const string& account_to_settle,
                                       const string& amount_to_settle,
                                       const string& symbol_or_id,
                                       bool broadcast = false )const;

      /** Creates or updates a bid on an MPA after global settlement.
       *
       * In order to revive a market-pegged asset after global settlement (aka
       * black swan), investors can bid collateral in order to take over part of
       * the debt and the settlement fund, see BSIP-0018. Updating an existing
       * bid to cover 0 debt will delete the bid.
       *
       * @param bidder the name or id of the account making the bid
       * @param debt_amount the amount of debt of the named asset to bid for
       * @param debt_symbol_or_id the symbol or id of the MPA to bid for
       * @param additional_collateral the amount of additional collateral to bid
       *        for taking over debt_amount. The asset type of this amount is
       *        determined automatically from \c debt_symbol_or_id.
       * @param broadcast true to broadcast the transaction on the network
       * @returns the signed transaction creating/updating the bid
       */
      signed_transaction bid_collateral( const string& bidder, const string& debt_amount,
                                         const string& debt_symbol_or_id,
                                         const string& additional_collateral, bool broadcast = false )const;

      /** Whitelist and blacklist accounts, primarily for transacting in whitelisted assets.
       *
       * Accounts can freely specify opinions about other accounts, in the form of either whitelisting or blacklisting
       * them. This information is used in chain validation only to determine whether an account is authorized to
       * transact in an asset type which enforces a whitelist, but third parties can use this information for other
       * uses as well, as long as it does not conflict with the use of whitelisted assets.
       *
       * An asset which enforces a whitelist specifies a list of accounts to maintain its whitelist, and a list of
       * accounts to maintain its blacklist. In order for a given account A to hold and transact in a whitelisted
       * asset S, A must be whitelisted by at least one of S's whitelist_authorities and blacklisted by none of S's
       * blacklist_authorities. If A receives a balance of S, and is later removed from the whitelist(s) which allowed
       * it to hold S, or added to any blacklist S specifies as authoritative, A's balance of S will be frozen until
       * A's authorization is reinstated.
       *
       * @param authorizing_account the account who is doing the whitelisting
       * @param account_to_list the account being whitelisted
       * @param new_listing_status the new whitelisting status
       * @param broadcast true to broadcast the transaction on the network
       * @returns the signed transaction changing the whitelisting status
       */
      signed_transaction whitelist_account( const string& authorizing_account,
                                            const string& account_to_list,
                                            account_whitelist_operation::account_listing new_listing_status,
                                            bool broadcast = false )const;

      /** Creates a committee_member object owned by the given account.
       *
       * An account can have at most one committee_member object.
       *
       * @param owner_account the name or id of the account which is creating the committee_member
       * @param url a URL to include in the committee_member record in the blockchain.  Clients may
       *            display this when showing a list of committee_members.  May be blank.
       * @param broadcast true to broadcast the transaction on the network
       * @returns the signed transaction registering a committee_member
       */
      signed_transaction create_committee_member( const string& owner_account,
                                                  const string& url,
                                                  bool broadcast = false )const;

      /** Lists all witnesses registered in the blockchain.
       * This returns a list of all account names that own witnesses, and the associated witness id,
       * sorted by name.  This lists witnesses whether they are currently voted in or not.
       *
       * Use the \c lowerbound and limit parameters to page through the list.  To retrieve all witnesss,
       * start by setting \c lowerbound to the empty string \c "", and then each iteration, pass
       * the last witness name returned as the \c lowerbound for the next \c list_witnesss() call.
       *
       * @param lowerbound the name of the first witness to return.  If the named witness does not exist,
       *                   the list will start at the witness that comes after \c lowerbound
       * @param limit the maximum number of witnesss to return (max: 1000)
       * @returns a list of witnesss mapping witness names to witness ids
       */
      map<string, witness_id_type, std::less<>> list_witnesses( const string& lowerbound, uint32_t limit )const;

      /** Lists all committee_members registered in the blockchain.
       * This returns a list of all account names that own committee_members, and the associated committee_member id,
       * sorted by name.  This lists committee_members whether they are currently voted in or not.
       *
       * Use the \c lowerbound and limit parameters to page through the list.  To retrieve all committee_members,
       * start by setting \c lowerbound to the empty string \c "", and then each iteration, pass
       * the last committee_member name returned as the \c lowerbound for the next \c list_committee_members() call.
       *
       * @param lowerbound the name of the first committee_member to return.  If the named committee_member does not
       *                   exist, the list will start at the committee_member that comes after \c lowerbound
       * @param limit the maximum number of committee_members to return (max: 1000)
       * @returns a list of committee_members mapping committee_member names to committee_member ids
       */
      map<string, committee_member_id_type, std::less<>> list_committee_members(
            const string& lowerbound, uint32_t limit )const;

      /** Returns information about the given witness.
       * @param owner_account the name or id of the witness account owner, or the id of the witness
       * @returns the information about the witness stored in the block chain
       */
      witness_object get_witness( const string& owner_account )const;

      /** Returns information about the given committee_member.
       * @param owner_account the name or id of the committee_member account owner, or the id of the committee_member
       * @returns the information about the committee_member stored in the block chain
       */
      committee_member_object get_committee_member( const string& owner_account )const;

      /** Creates a witness object owned by the given account.
       *
       * An account can have at most one witness object.
       *
       * @param owner_account the name or id of the account which is creating the witness
       * @param url a URL to include in the witness record in the blockchain.  Clients may
       *            display this when showing a list of witnesses.  May be blank.
       * @param broadcast true to broadcast the transaction on the network
       * @returns the signed transaction registering a witness
       */
      signed_transaction create_witness( const string& owner_account,
                                         const string& url,
                                         bool broadcast = false )const;

      /**
       * Update a witness object owned by the given account.
       *
       * @param witness_name The name of the witness's owner account.
       *                     Also accepts the ID of the owner account or the ID of the witness.
       * @param url Same as for create_witness.  The empty string makes it remain the same.
       * @param block_signing_key The new block signing public key.  The empty string makes it remain the same.
       * @param broadcast true if you wish to broadcast the transaction.
       * @return the signed transaction
       */
      signed_transaction update_witness( const string& witness_name,
                                         const string& url,
                                         const string& block_signing_key,
                                         bool broadcast = false )const;


      /**
       * Create a worker object.
       *
       * @param owner_account The account which owns the worker and will be paid
       * @param work_begin_date When the work begins
       * @param work_end_date When the work ends
       * @param daily_pay Amount of pay per day (NOT per maint interval)
       * @param name Any text
       * @param url Any text
       * @param worker_settings {"type" : "burn"|"refund"|"vesting", "pay_vesting_period_days" : x}
       * @param broadcast true if you wish to broadcast the transaction.
       * @return the signed transaction
       */
      signed_transaction create_worker(
         const string& owner_account,
         const time_point_sec& work_begin_date,
         const time_point_sec& work_end_date,
         const share_type& daily_pay,
         const string& name,
         const string& url,
         const variant& worker_settings,
         bool broadcast = false
         )const;

      /**
       * Update your votes for workers
       *
       * @param account The account which will pay the fee and update votes.
       * @param delta {"vote_for" : [...], "vote_against" : [...], "vote_abstain" : [...]}
       * @param broadcast true if you wish to broadcast the transaction.
       * @return the signed transaction
       */
      signed_transaction update_worker_votes(
         const string& account,
         const worker_vote_delta& delta,
         bool broadcast = false
         )const;

      /**
       * Create a hashed time lock contract
       *
       * @param source The account that will reserve the funds (and pay the fee)
       * @param destination The account that will receive the funds if the preimage is presented
       * @param amount the amount of the asset that is to be traded
       * @param asset_symbol_or_id The asset that is to be traded
       * @param hash_algorithm the algorithm used to generate the hash from the preimage. Can be RIPEMD160 or SHA256.
       * @param preimage_hash the hash of the preimage
       * @param preimage_size the size of the preimage in bytes
       * @param claim_period_seconds how long after creation until the lock expires
       * @param memo the memo
       * @param broadcast true if you wish to broadcast the transaction
       * @return the signed transaction
       */
      signed_transaction htlc_create( const string& source, const string& destination,
            const string& amount, const string& asset_symbol_or_id, const string& hash_algorithm,
            const string& preimage_hash, uint32_t preimage_size,
            uint32_t claim_period_seconds, const string& memo, bool broadcast = false ) const;

      /****
       * Update a hashed time lock contract
       *
       * @param htlc_id The object identifier of the HTLC on the blockchain
       * @param issuer Who is performing this operation (and paying the fee)
       * @param preimage the preimage that should evaluate to the preimage_hash
       * @return the signed transaction
       */
      signed_transaction htlc_redeem( const htlc_id_type& htlc_id, const string& issuer, const string& preimage,
            bool broadcast = false ) const;

      /*****
       * Increase the timelock on an existing HTLC
       *
       * @param htlc_id The object identifier of the HTLC on the blockchain
       * @param issuer Who is performing this operation (and paying the fee)
       * @param seconds_to_add how many seconds to add to the existing timelock
       * @param broadcast true to broadcast to the network
       * @return the signed transaction
       */
      signed_transaction htlc_extend( const htlc_id_type& htlc_id, const string& issuer, uint32_t seconds_to_add,
            bool broadcast = false ) const;

      /**
       * Get information about a vesting balance object or vesting balance objects owned by an account.
       *
       * @param account_name An account name, account ID, or vesting balance object ID.
       * @return a list of vesting balance objects with additional info
       */
      vector< vesting_balance_object_with_info > get_vesting_balances( const string& account_name )const;

      /**
       * Withdraw a vesting balance.
       *
       * @param witness_name The account name of the witness, also accepts account ID or vesting balance ID type.
       * @param amount The amount to withdraw.
       * @param asset_symbol_or_id The symbol or id of the asset to withdraw.
       * @param broadcast true if you wish to broadcast the transaction
       * @return the signed transaction
       */
      signed_transaction withdraw_vesting(
         const string& witness_name,
         const string& amount,
         const string& asset_symbol_or_id,
         bool broadcast = false )const;

      /** Vote for a given committee_member.
       *
       * An account can publish a list of all committee_members they approve of.  This
       * command allows you to add or remove committee_members from this list.
       * Each account's vote is weighted according to the number of voting stake
       * owned by that account at the time the votes are tallied.
       *
       * @note you cannot vote against a committee_member, you can only vote for the committee_member
       *       or not vote for the committee_member.
       *
       * @param voting_account the name or id of the account who is voting with their stake
       * @param committee_member the name or id of the committee_member's owner account
       * @param approve true if you wish to vote in favor of that committee_member, false to
       *                remove your vote in favor of that committee_member
       * @param broadcast true if you wish to broadcast the transaction
       * @return the signed transaction changing your vote for the given committee_member
       */
      signed_transaction vote_for_committee_member( const string& voting_account,
                                                    const string& committee_member,
                                                    bool approve,
                                                    bool broadcast = false )const;

      /** Vote for a given witness.
       *
       * An account can publish a list of all witnesses they approve of.  This
       * command allows you to add or remove witnesses from this list.
       * Each account's vote is weighted according to the number of voting stake
       * owned by that account at the time the votes are tallied.
       *
       * @note you cannot vote against a witness, you can only vote for the witness
       *       or not vote for the witness.
       *
       * @param voting_account the name or id of the account who is voting with their stake
       * @param witness the name or id of the witness' owner account
       * @param approve true if you wish to vote in favor of that witness, false to
       *                remove your vote in favor of that witness
       * @param broadcast true if you wish to broadcast the transaction
       * @return the signed transaction changing your vote for the given witness
       */
      signed_transaction vote_for_witness( const string& voting_account,
                                           const string& witness,
                                           bool approve,
                                           bool broadcast = false )const;

      /** Set the voting proxy for an account.
       *
       * If a user does not wish to take an active part in voting, they can choose
       * to allow another account to vote their stake.
       *
       * Setting a vote proxy does not remove your previous votes from the blockchain,
       * they remain there but are ignored.  If you later null out your vote proxy,
       * your previous votes will take effect again.
       *
       * This setting can be changed at any time.
       *
       * @param account_to_modify the name or id of the account to update
       * @param voting_account the name or id of an account authorized to vote account_to_modify's stake,
       *                       or null to vote your own stake
       *
       * @param broadcast true if you wish to broadcast the transaction
       * @return the signed transaction changing your vote proxy settings
       */
      signed_transaction set_voting_proxy( const string& account_to_modify,
                                           const optional<string>& voting_account,
                                           bool broadcast = false )const;

      /** Set your vote for the number of witnesses and committee_members in the system.
       *
       * Each account can voice their opinion on how many committee_members and how many
       * witnesses there should be in the active committee_member/active witness list.  These
       * are independent of each other.  You must vote your approval of at least as many
       * committee_members or witnesses as you claim there should be (you can't say that there should
       * be 20 committee_members but only vote for 10).
       *
       * There are maximum values for each set in the blockchain parameters (currently
       * defaulting to 1001).
       *
       * This setting can be changed at any time.  If your account has a voting proxy
       * set, your preferences will be ignored.
       *
       * @param account_to_modify the name or id of the account to update
       * @param desired_number_of_witnesses desired number of active witnesses
       * @param desired_number_of_committee_members desired number of active committee members
       *
       * @param broadcast true if you wish to broadcast the transaction
       * @return the signed transaction changing your vote proxy settings
       */
      signed_transaction set_desired_witness_and_committee_member_count( const string& account_to_modify,
                                                                uint16_t desired_number_of_witnesses,
                                                                uint16_t desired_number_of_committee_members,
                                                                bool broadcast = false )const;

      /** Signs a transaction.
       *
       * Given a fully-formed transaction that is only lacking signatures, this signs
       * the transaction with the necessary keys and optionally broadcasts the transaction
       * @param tx the transaction to be signed
       * @param broadcast true if you wish to broadcast the transaction
       * @return the signed version of the transaction
       */
      signed_transaction sign_transaction( const signed_transaction& tx, bool broadcast = false )const;

      /** Signs a transaction.
       *
       * Given a fully-formed transaction that is only lacking signatures, this signs
       * the transaction with the inferred necessary keys and the explicitly provided keys,
       * and optionally broadcasts the transaction
       * @param tx the transaction to be signed
       * @param signing_keys Keys that must be used when signing the transaction
       * @param broadcast true if you wish to broadcast the transaction
       * @return the signed version of the transaction
       */
      signed_transaction sign_transaction2( const signed_transaction& tx,
                                            const vector<public_key_type>& signing_keys = vector<public_key_type>(),
                                            bool broadcast = true )const;


      /** Get transaction signers.
       *
       * Returns information about who signed the transaction, specifically,
       * the corresponding public keys of the private keys used to sign the transaction.
       * @param tx the signed transaction
       * @return the set of public_keys
       */
      flat_set<public_key_type> get_transaction_signers( const signed_transaction& tx ) const;

      /** Get key references.
       *
       * Returns accounts related to given public keys.
       * @param keys public keys to search for related accounts
       * @return the set of related accounts
       */
      vector<flat_set<account_id_type>> get_key_references( const vector<public_key_type>& keys ) const;

      /** Returns an uninitialized object representing a given blockchain operation.
       *
       * This returns a default-initialized object of the given type. It can be used
       * during early development of the wallet when we don't yet have custom commands for
       * creating all of the operations the blockchain supports.
       *
       * Any operation the blockchain supports can be created using the transaction builder's
       * \c add_operation_to_builder_transaction() , but to do that from the CLI you need to
       * know what the JSON form of the operation looks like.  This will give you a template
       * you can fill in.  It's better than nothing.
       *
       * @param operation_type the type of operation to return, must be one of the
       *                       operations defined in `graphene/protocol/operations.hpp`
       *                       (e.g., "global_parameters_update_operation")
       * @return a default-constructed operation of the given type
       */
      operation get_prototype_operation( const string& operation_type )const;

      /** Creates a transaction to propose a parameter change.
       *
       * Multiple parameters can be specified if an atomic change is
       * desired.
       *
       * @param proposing_account The account paying the fee to propose the tx
       * @param expiration_time Timestamp specifying when the proposal will either take effect or expire.
       * @param changed_values The values to change. All other chain parameters are filled in with default values
       * @param broadcast true if you wish to broadcast the transaction
       * @return the signed version of the transaction
       */
      signed_transaction propose_parameter_change(
         const string& proposing_account,
         const time_point_sec& expiration_time,
         const variant_object& changed_values,
         bool broadcast = false )const;

      /** Propose a fee change.
       *
       * @param proposing_account The account paying the fee to propose the tx
       * @param expiration_time Timestamp specifying when the proposal will either take effect or expire.
       * @param changed_values Map of operation type to new fee.  Operations may be specified by name or ID.
       *    The "scale" key changes the scale.  All other operations will maintain current values.
       * @param broadcast true if you wish to broadcast the transaction
       * @return the signed version of the transaction
       */
      signed_transaction propose_fee_change(
         const string& proposing_account,
         const time_point_sec& expiration_time,
         const variant_object& changed_values,
         bool broadcast = false )const;

      /** Approve or disapprove a proposal.
       *
       * @param fee_paying_account The account paying the fee for the op.
       * @param proposal_id The proposal to modify.
       * @param delta Members contain approvals to create or remove.  In JSON you can leave empty members undefined.
       * @param broadcast true if you wish to broadcast the transaction
       * @return the signed version of the transaction
       */
      signed_transaction approve_proposal(
         const string& fee_paying_account,
         const string& proposal_id,
         const approval_delta& delta,
         bool broadcast /* = false */
         )const;

      /**
       * Returns the order book for the market base:quote.
       * @param base symbol or ID of the base asset
       * @param quote symbol or ID of the quote asset
       * @param limit depth of the order book to retrieve, for bids and asks each, capped at 50
       * @return Order book of the market
       */
      order_book get_order_book( const string& base, const string& quote, uint32_t limit = 50 )const;

      /** Signs a transaction.
       *
       * Given a fully-formed transaction with or without signatures, signs
       * the transaction with the owned keys and optionally broadcasts the
       * transaction.
       *
       * @param tx the transaction to add signature to
       * @param broadcast true if you wish to broadcast the transaction
       *
       * @return the signed transaction
       */
      signed_transaction add_transaction_signature( const signed_transaction& tx,
                                                    bool broadcast = false )const;

      void dbg_make_uia( const string& creator, const string& symbol )const;
      void dbg_make_mia( const string& creator, const string& symbol )const;
      void dbg_push_blocks( const string& src_filename, uint32_t count )const;
      void dbg_generate_blocks( const string& debug_wif_key, uint32_t count )const;
      void dbg_stream_json_objects( const string& filename )const;
      void dbg_update_object( const variant_object& update )const;

      void flood_network( const string& prefix, uint32_t number_of_transactions )const;

      void network_add_nodes( const vector<string>& nodes )const;
      vector< variant > network_get_connected_peers()const;

      /**
       *  Used to transfer from one set of blinded balances to another
       */
      blind_confirmation blind_transfer_help( const string& from_key_or_label,
                                              const string& to_key_or_label,
                                              const string& amount,
                                              const string& symbol,
                                              bool broadcast = false,
                                              bool to_temp = false )const;


      std::map< string, std::function< string( const variant&, const fc::variants& ) >, std::less<> >
            get_result_formatters() const;

      void encrypt_keys()const;

      /**
       * Manage account storage map(key->value) by using the custom operations plugin.
       *
       * Each account can optionally add random information in the form of a key-value map
       * to be retrieved by any interested party.
       *
       * @param account The account name or ID that we are adding additional information to.
       * @param catalog The name of the catalog the operation will insert data to.
       * @param is_to_remove true if you want to remove stuff from a catalog.
       * @param key_values The map to be inserted/removed to/from the catalog
       * @param broadcast true if you wish to broadcast the transaction
       *
       * @return The signed transaction
       */
      signed_transaction account_store_map( const string& account, const string& catalog, bool is_to_remove,
            const flat_map<string, optional<string>>& key_values, bool broadcast )const;

      /**
       * Get \c account_storage_object of an account by using the custom operations plugin.
       *
       * Storage data added to the map with @ref account_store_map will be returned.
       *
       * @param account Account name or ID to get stored data from.
       * @param catalog The catalog to retrieve.
       *
       * @return An \c account_storage_object or empty.
       */
      vector<account_storage_object> get_account_storage( const string& account, const string& catalog )const;

};

} }

extern template class fc::api<graphene::wallet::wallet_api>;

FC_API( graphene::wallet::wallet_api,
        (help)
        (gethelp)
        (info)
        (about)
        (begin_builder_transaction)
        (add_operation_to_builder_transaction)
        (replace_operation_in_builder_transaction)
        (set_fees_on_builder_transaction)
        (preview_builder_transaction)
        (sign_builder_transaction)
        (sign_builder_transaction2)
        (broadcast_transaction)
        (propose_builder_transaction)
        (propose_builder_transaction2)
        (remove_builder_transaction)
        (is_new)
        (is_locked)
        (lock)(unlock)(set_password)
        (dump_private_keys)
        (list_my_accounts)
        (list_accounts)
        (list_account_balances)
        (list_assets)
        (get_asset_count)
        (import_key)
        (import_accounts)
        (import_account_keys)
        (import_balance)
        (suggest_brain_key)
        (derive_owner_keys_from_brain_key)
        (register_account)
        (upgrade_account)
        (create_account_with_brain_key)
        (sell_asset)
        (borrow_asset)
        (borrow_asset_ext)
        (cancel_order)
        (transfer)
        (transfer2)
        (get_transaction_id)
        (create_asset)
        (update_asset)
        (update_asset_issuer)
        (update_bitasset)
        (get_htlc)
        (update_asset_feed_producers)
        (publish_asset_feed)
        (issue_asset)
        (get_asset)
        (get_asset_id)
        (get_asset_name)
        (get_asset_symbol)
        (get_bitasset_data)
        (fund_asset_fee_pool)
        (claim_asset_fee_pool)
        (reserve_asset)
        (global_settle_asset)
        (settle_asset)
        (bid_collateral)
        (whitelist_account)
        (create_committee_member)
        (get_witness)
        (get_committee_member)
        (list_witnesses)
        (list_committee_members)
        (create_witness)
        (update_witness)
        (create_worker)
        (update_worker_votes)
        (htlc_create)
        (htlc_redeem)
        (htlc_extend)
        (get_vesting_balances)
        (withdraw_vesting)
        (vote_for_committee_member)
        (vote_for_witness)
        (set_voting_proxy)
        (set_desired_witness_and_committee_member_count)
        (get_account)
        (get_account_id)
        (get_account_name)
        (get_block)
        (get_account_count)
        (get_account_history)
        (get_relative_account_history)
        (get_account_history_by_operations)
        (get_collateral_bids)
        (is_public_key_registered)
        (get_full_account)
        (get_market_history)
        (get_global_properties)
        (get_dynamic_global_properties)
        (get_object)
        (get_private_key)
        (load_wallet_file)
        (normalize_brain_key)
        (get_account_limit_orders)
        (get_limit_orders)
        (get_call_orders)
        (get_settle_orders)
        (save_wallet_file)
        (serialize_transaction)
        (sign_transaction)
        (sign_transaction2)
        (add_transaction_signature)
        (get_transaction_signers)
        (get_key_references)
        (get_prototype_operation)
        (propose_parameter_change)
        (propose_fee_change)
        (approve_proposal)
        (dbg_make_uia)
        (dbg_make_mia)
        (dbg_push_blocks)
        (dbg_generate_blocks)
        (dbg_stream_json_objects)
        (dbg_update_object)
        (flood_network)
        (network_add_nodes)
        (network_get_connected_peers)
        (sign_memo)
        (read_memo)
        (pq_create_master_seed)
        (pq_export_master_seed)
        (pq_import_master_seed)
        (pq_use_light_profile)
        (pq_get_public_key)
        (pq_get_dual_family_keys)
        (pq_generate_recovery_key)
        (pq_sign_digest)
        (pq_verify_signature)
        (pq_get_hybrid_public_key)
        (pq_encrypt_message)
        (pq_decrypt_message)
        (pq_set_dual_family_authority)
        (pq_sign_transaction_v2)
        (pq_sign_builder_transaction_v2)
        (broadcast_transaction_v2)
        (pq_get_pending_changes)
        (pq_get_feed_producer_readiness)
        (pq_get_governance_readiness)
        (pq_set_witness_signing_keys)
        (pq_get_witness_key_config)
        (pq_set_memo_key)
        (pq_transfer)
        (pq_issue_asset)
        (pq_htlc_create)
        (pq_read_memo)
        (pq_set_recovery_commitment)
        (pq_confirm_recovery_commitment)
        (pq_recover_account)
        (pq_withdraw_recovery)
        (pq_contest_recovery)
        (pq_set_guardians)
        (pq_resolve_dispute)
        (pq_recovery_key_pending_change)
        (pq_set_sentinels)
        (pq_sentinel_cancel)
        (pq_sentinel_freeze)
        (pq_confirm_sentinel_freeze)
        (pq_set_vault)
        (pq_cancel_pending_change)
        (sign_message)
        (verify_message)
        (verify_signed_message)
        (verify_encapsulated_message)
        (set_key_label)
        (get_key_label)
        (get_public_key)
        (get_blind_accounts)
        (get_my_blind_accounts)
        (get_blind_balances)
        (create_blind_account)
        (transfer_to_blind)
        (transfer_from_blind)
        (blind_transfer)
        (blind_history)
        (receive_blind_transfer)
        (get_order_book)
        (account_store_map)
        (get_account_storage)
        (quit)
      )
