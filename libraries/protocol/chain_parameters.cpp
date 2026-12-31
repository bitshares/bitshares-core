#include <graphene/protocol/chain_parameters.hpp>
#include <graphene/protocol/fee_schedule.hpp>

#include <fc/io/raw.hpp>

namespace graphene { namespace protocol {

   const fc::time_point_sec chain_parameters::KA_HARDFORK_BTS_KA_1_TIME_SEC = fc::time_point_sec(1924992000 + 90*86400);

   chain_parameters::chain_parameters() {
       current_fees = std::make_shared<fee_schedule>();
   }

   // copy constructor
   chain_parameters::chain_parameters(const chain_parameters& other)
   {
      current_fees = std::make_shared<fee_schedule>(*other.current_fees);
      safe_copy(*this, other);
   }

   // copy assignment
   chain_parameters& chain_parameters::operator=(const chain_parameters& other)
   {
      if (&other != this)
      {
         current_fees = std::make_shared<fee_schedule>(*other.current_fees);
         safe_copy(*this, other);
      }
      return *this;
   }

   // copies the easy stuff
   void chain_parameters::safe_copy(chain_parameters& to, const chain_parameters& from)
   {
      to.block_interval = from.block_interval;
      to.maintenance_interval = from.maintenance_interval;
      to.maintenance_skip_slots = from.maintenance_skip_slots;
      to.committee_proposal_review_period = from.committee_proposal_review_period;
      to.maximum_transaction_size = from.maximum_transaction_size;
      to.maximum_block_size = from.maximum_block_size;
      to.maximum_time_until_expiration = from.maximum_time_until_expiration;
      to.maximum_proposal_lifetime = from.maximum_proposal_lifetime;
      to.maximum_asset_whitelist_authorities = from.maximum_asset_whitelist_authorities;
      to.maximum_asset_feed_publishers = from.maximum_asset_feed_publishers;
      to.maximum_witness_count = from.maximum_witness_count;
      to.maximum_committee_count = from.maximum_committee_count;
      to.maximum_authority_membership = from.maximum_authority_membership;
      to.reserve_percent_of_fee = from.reserve_percent_of_fee;
      to.network_percent_of_fee = from.network_percent_of_fee;
      to.lifetime_referrer_percent_of_fee = from.lifetime_referrer_percent_of_fee;
      to.cashback_vesting_period_seconds = from.cashback_vesting_period_seconds;
      to.cashback_vesting_threshold = from.cashback_vesting_threshold;
      to.count_non_member_votes = from.count_non_member_votes;
      to.allow_non_member_whitelists = from.allow_non_member_whitelists;
      to.witness_pay_per_block = from.witness_pay_per_block;
      to.witness_pay_vesting_seconds = from.witness_pay_vesting_seconds;
      to.worker_budget_per_day = from.worker_budget_per_day;
      to.max_predicate_opcode = from.max_predicate_opcode;
      to.fee_liquidation_threshold = from.fee_liquidation_threshold;
      to.accounts_per_fee_scale = from.accounts_per_fee_scale;
      to.account_fee_scale_bitshifts = from.account_fee_scale_bitshifts;
      to.max_authority_depth = from.max_authority_depth;
      to.extensions = from.extensions;
   }

   // move constructor
   chain_parameters::chain_parameters(chain_parameters&& other)
   {
      current_fees = std::move(other.current_fees);
      safe_copy(*this, other);
   }

   // move assignment
   chain_parameters& chain_parameters::operator=(chain_parameters&& other)
   {
      if (&other != this)
      {
         current_fees = std::move(other.current_fees);
         safe_copy(*this, other);
      }
      return *this;
   }

   void chain_parameters::validate()const
   {
      get_current_fees().validate();
      FC_ASSERT( reserve_percent_of_fee <= GRAPHENE_100_PERCENT );
      FC_ASSERT( network_percent_of_fee <= GRAPHENE_100_PERCENT );
      FC_ASSERT( lifetime_referrer_percent_of_fee <= GRAPHENE_100_PERCENT );
      FC_ASSERT( network_percent_of_fee + lifetime_referrer_percent_of_fee <= GRAPHENE_100_PERCENT );

      FC_ASSERT( block_interval >= GRAPHENE_MIN_BLOCK_INTERVAL );
      FC_ASSERT( block_interval <= GRAPHENE_MAX_BLOCK_INTERVAL );
      FC_ASSERT( block_interval > 0 );
      FC_ASSERT( maintenance_interval > block_interval,
                 "Maintenance interval must be longer than block interval" );
      FC_ASSERT( maintenance_interval % block_interval == 0,
                 "Maintenance interval must be a multiple of block interval" );
      FC_ASSERT( maximum_transaction_size >= GRAPHENE_MIN_TRANSACTION_SIZE_LIMIT,
                 "Transaction size limit is too low" );
      /* Note: the default GRAPHENE_DEFAULT_MAX_TRANSACTION_SIZE (config.hpp)
       * is now 1 MiB so a hard-fork chain can carry PQ authorities and
       * ML-DSA-87 signatures (4627 bytes each). A committee proposal may still
       * lower this via maximum_transaction_size; values below one PQ signature
       * would make PQ transactions unbroadcastable but that is a governance
       * decision, not a consensus validation error (db_block.cpp rejects
       * oversized transactions at apply time). */
      FC_ASSERT( maximum_block_size >= GRAPHENE_MIN_BLOCK_SIZE_LIMIT,
                 "Block size limit is too low" );
      FC_ASSERT( maximum_time_until_expiration > block_interval,
                 "Maximum transaction expiration time must be greater than a block interval" );
      FC_ASSERT( maximum_proposal_lifetime - committee_proposal_review_period > block_interval,
                 "Committee proposal review period must be less than the maximum proposal lifetime" );
      if( extensions.value.market_fee_network_percent.valid() )
      {
         FC_ASSERT( *extensions.value.market_fee_network_percent <= 3000, // GRAPHENE_100_PERCENT is 10000
                    "The market_fee_network_percent parameter can not exceed 30%" );
      }
      if( extensions.value.maker_fee_discount_percent.valid() )
      {
         FC_ASSERT( *extensions.value.maker_fee_discount_percent <= GRAPHENE_100_PERCENT,
                    "The maker_fee_discount_percent parameter can not exceed 100%" );
      }
      if( extensions.value.disabled_pq_schemes.valid() )
      {
         const uint32_t disabled = *extensions.value.disabled_pq_schemes;
         FC_ASSERT( (disabled & ~PQ_VALID_DISABLED_MASK) == 0,
                    "disabled_pq_schemes contains unknown bits" );
         FC_ASSERT( (disabled & PQ_APPROVED_SCHEME_MASK) == 0,
                    "Cannot disable the approved ML-DSA-87 PQ signature scheme (tag 0)" );
      }
      if( extensions.value.pq_authority_deadline.valid() )
      {
         // Zero means unset. An explicit zero is rejected when it accompanies
         // emergency sunset; absence is rejected by the committee evaluator.
         FC_ASSERT( *extensions.value.pq_authority_deadline != 0 ||
                    !extensions.value.pq_emergency_sunset.valid() ||
                    !*extensions.value.pq_emergency_sunset,
                    "pq_emergency_sunset requires a nonzero pq_authority_deadline" );
      }
      if( extensions.value.pq_witness_deadline.valid() )
      {
         // Activation-relative minimum is enforced with recorded chain state in
         // the committee evaluator. An explicit zero is not a valid deadline.
         FC_ASSERT( *extensions.value.pq_witness_deadline != 0,
                    "pq_witness_deadline must be nonzero when present" );
      }

      // GLM F5: bounds on PQ parameters
      if( extensions.value.pq_signature_data_fee.valid() )
      {
         // Cap at 100000 to prevent a fee so high it bricks all PQ transactions
         // (0xFFFFFFFF would make even a single byte of PQ signature data cost
         // more than the maximum possible transaction fee).
         if( *extensions.value.pq_signature_data_fee > 100000 )
            FC_THROW_EXCEPTION( fc::exception,
                                "pq_signature_data_fee must not exceed 100000" );
      }

      if( extensions.value.maximum_signature_data_size.valid() )
      {
         // A zero budget disables PQ signature byte enforcement entirely,
         // allowing unlimited PQ signature data per block. Require a minimum
         // non-zero budget of 4660 bytes (one ML-DSA-87 signature) when set.
         if( *extensions.value.maximum_signature_data_size != 0 &&
             *extensions.value.maximum_signature_data_size < 4660 )
            FC_THROW_EXCEPTION( fc::exception,
                                "maximum_signature_data_size must be 0 (unlimited) or at least 4660 bytes" );
      }

      if( extensions.value.pq_exit_window_seconds.valid() )
      {
         // BSIP-141: exit window must be at least 365 days to give users
         // adequate time to migrate to PQ authorities before confidential
         // operations are disabled.
         if( *extensions.value.pq_exit_window_seconds < 365u * 86400u )
            FC_THROW_EXCEPTION( fc::exception,
                                "pq_exit_window_seconds must be at least 365 days (31536000 seconds)" );
      }

      if( extensions.value.pq_migration_percent.valid() )
      {
         // Gate G2: pq_migration_percent is tenths of a percent, so 10000 = 100%.
         // Values above 100% are meaningless.
         if( *extensions.value.pq_migration_percent > 10000u )
            FC_THROW_EXCEPTION( fc::exception,
                                "pq_migration_percent must not exceed 10000 (100 percent)" );
      }

      // Stealth ext validation (Track-B, indices 19-21)
      if( extensions.value.oracle_guard_delay_sec.valid() )
      {
         FC_ASSERT( *extensions.value.oracle_guard_delay_sec <= GRAPHENE_ORACLE_GUARD_MAX_DELAY_SEC,
                    "oracle_guard_delay_sec must not exceed GRAPHENE_ORACLE_GUARD_MAX_DELAY_SEC" );
      }
      if( extensions.value.stealth_active.valid() )
      {
         // stealth_active requires pq_serialization_active to be true first
         FC_ASSERT( extensions.value.pq_serialization_active.valid() &&
                    *extensions.value.pq_serialization_active,
                    "stealth_active requires pq_serialization_active to be enabled first" );
      }
   }

   uint16_t chain_parameters::get_market_fee_network_percent() const
   {
      return extensions.value.market_fee_network_percent.valid() ?
                *extensions.value.market_fee_network_percent : 0;
   }

   uint16_t chain_parameters::get_maker_fee_discount_percent() const
   {
      return extensions.value.maker_fee_discount_percent.valid() ?
                *extensions.value.maker_fee_discount_percent : 0;
   }

   uint32_t chain_parameters::get_pq_signature_data_fee() const
   {
      return extensions.value.pq_signature_data_fee.valid() ?
                *extensions.value.pq_signature_data_fee : 0;
   }

   uint32_t chain_parameters::get_maximum_signature_data_size() const
   {
      // GOV-21: default-on signature-byte budget when the extension is unset.
      // An explicit 0 still means unlimited (governance opt-out), matching
      // validate() and pq_signature_store.
      return extensions.value.maximum_signature_data_size.valid() ?
                *extensions.value.maximum_signature_data_size :
                GRAPHENE_DEFAULT_MAX_SIGNATURE_DATA_SIZE;
   }

uint32_t chain_parameters::get_maximum_signature_count() const
{
   // Derive from authority membership limits: max_authority_membership * max_authority_depth * typical_ops_per_block
   // This ensures the count cap scales with the configured authority limits.
   // These are top-level chain_parameters fields, not in the extensions struct.
   const uint32_t max_membership = maximum_authority_membership > 0 ? maximum_authority_membership : 10;
   const uint32_t max_depth = max_authority_depth > 0 ? max_authority_depth : 2;
   const uint32_t typical_ops = 100;  // Conservative estimate for ops per block
   return max_membership * max_depth * typical_ops;
}

   uint32_t chain_parameters::get_pq_activation_block_num() const
   {
      return extensions.value.pq_activation_block_num.valid() ?
                *extensions.value.pq_activation_block_num : 0;
   }

   bool chain_parameters::get_pq_serialization_active() const
   {
      return extensions.value.pq_serialization_active.valid() ?
                *extensions.value.pq_serialization_active : false;
   }

   uint32_t chain_parameters::get_disabled_pq_schemes() const
   {
      return extensions.value.disabled_pq_schemes.valid() ?
                *extensions.value.disabled_pq_schemes : 0;
   }

   bool chain_parameters::get_pq_emergency_sunset() const
   {
      return extensions.value.pq_emergency_sunset.valid() ?
                *extensions.value.pq_emergency_sunset : false;
   }

   uint32_t chain_parameters::get_pq_authority_deadline() const
   {
      return extensions.value.pq_authority_deadline.valid() ?
                *extensions.value.pq_authority_deadline : 0;
   }

   uint32_t chain_parameters::get_pq_sunset_deadline() const
   {
      // Emergency sunset requires an explicit pq_authority_deadline. Returning
      // it here avoids a moving head_block_time fallback that never expires.
      return get_pq_authority_deadline();
   }

   uint32_t chain_parameters::get_pq_witness_deadline() const
   {
      return extensions.value.pq_witness_deadline.valid() ?
                *extensions.value.pq_witness_deadline : 0;
   }

   bool chain_parameters::get_pq_protected_profile_active() const
   {
      return extensions.value.pq_protected_profile_active.valid() ?
                *extensions.value.pq_protected_profile_active : false;
   }

   uint32_t chain_parameters::get_pq_migration_percent() const
   {
      return extensions.value.pq_migration_percent.valid() ?
                *extensions.value.pq_migration_percent : 0;
   }

   uint32_t chain_parameters::get_pq_exit_window_seconds() const
   {
      return extensions.value.pq_exit_window_seconds.valid() ?
                *extensions.value.pq_exit_window_seconds : 365u * 86400u;
   }

   uint32_t chain_parameters::get_pq_confidential_disabled_time() const
   {
      return extensions.value.pq_confidential_disabled_time.valid() ?
                *extensions.value.pq_confidential_disabled_time : 0u;
   }

/// Returns the canary public key as a Base58 string, or empty if not set.
std::string chain_parameters::get_pq_canary_public_key() const
{
   return extensions.value.pq_canary_public_key.valid() ?
             *extensions.value.pq_canary_public_key : std::string();
}

/// Returns the canary signature as a hex string, or empty if not set.
std::string chain_parameters::get_pq_canary_signature() const
{
   return extensions.value.pq_canary_signature.valid() ?
             *extensions.value.pq_canary_signature : std::string();
}

bool chain_parameters::get_pq_key_addressing_active() const
{
   return extensions.value.pq_key_addressing_active.valid() ?
             *extensions.value.pq_key_addressing_active : false;
}

uint32_t chain_parameters::get_oracle_guard_delay_sec() const
{
   return extensions.value.oracle_guard_delay_sec.valid() ?
             *extensions.value.oracle_guard_delay_sec : GRAPHENE_ORACLE_GUARD_DEFAULT_DELAY_SEC;
}

bool chain_parameters::get_stealth_active() const
{
   return extensions.value.stealth_active.valid() ?
             *extensions.value.stealth_active : false;
}
}}
GRAPHENE_IMPLEMENT_EXTERNAL_SERIALIZATION( graphene::protocol::chain_parameters )
