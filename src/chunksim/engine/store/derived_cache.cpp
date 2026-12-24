#include "store/derived_cache.hpp"

#include <zstd.h>

#include <algorithm>

#include "model/json.hpp"
#include "model/sha256.hpp"
#include "store/archive.hpp"

#ifndef CHUNKSIM_DPS_DIGEST
#define CHUNKSIM_DPS_DIGEST ""
#endif

namespace chunksim::derived_cache {
namespace {

// Bump for a change to what the bytes mean: `archive.hpp`'s lists.
constexpr const char* kFormat = "1";
// Bump for a change to what deriving a state *answers*.
constexpr const char* kDerivationModel = "1";
// Bump for a change to what pricing one answers.
constexpr const char* kPricingModel = "216";
// zstd's own default. Level 9 buys 2.6 percentage points for 4x the write
// cost, which is the wrong trade for something written once and read often.
constexpr int kLevel = 3;

std::string pack(const std::string& raw) {
  const std::unique_ptr<ZSTD_CCtx, decltype(&ZSTD_freeCCtx)> context(ZSTD_createCCtx(), &ZSTD_freeCCtx);
  ZSTD_CCtx_setParameter(context.get(), ZSTD_c_compressionLevel, kLevel);
  ZSTD_CCtx_setParameter(context.get(), ZSTD_c_checksumFlag, 1);
  std::string out(ZSTD_compressBound(raw.size()), '\0');
  const std::size_t size = ZSTD_compress2(context.get(), out.data(), out.size(), raw.data(), raw.size());
  if (ZSTD_isError(size)) throw std::runtime_error(std::string("could not compress: ") + ZSTD_getErrorName(size));
  out.resize(size);
  return out;
}

// Whatever was stored, or `None` if the bytes are unusable.
//
// Every failure mode - truncated file, wrong codec, a pickle from an
// incompatible build - answers `None`, because the caller's response to all
// of them is identical and correct: recompute it. A cache is never a reason
// for a command to fail.
std::optional<std::string> unpack(std::string_view blob) {
  constexpr unsigned long long kMost = 1ull << 30;
  const unsigned long long size = ZSTD_getFrameContentSize(blob.data(), blob.size());
  if (size == ZSTD_CONTENTSIZE_UNKNOWN || size == ZSTD_CONTENTSIZE_ERROR || size > kMost) return std::nullopt;
  std::string out(static_cast<std::size_t>(size), '\0');
  if (ZSTD_decompress(out.data(), out.size(), blob.data(), blob.size()) != size) return std::nullopt;
  return out;
}

void add(std::string& material, std::string_view name, std::string_view value) {
  json::quote(material, name);
  material += ':';
  json::quote(material, value);
  material += ',';
}

std::string key_of(std::string material, const Dict& unlocked) {
  std::vector<std::string_view> held;
  for (const auto& [chunk, _] : unlocked) held.push_back(str(chunk));
  std::ranges::sort(held);
  for (const std::string_view chunk : held) material.append(chunk) += ' ';
  return sha256(material) + "." + kSuffix;
}

std::string digest_or_empty(const auto& locate) {
  try {
    return cache::file_digest(locate());
  } catch (const cache::Miss&) {
    return "";
  }
}

// Of the calculator's sources, taken when they were compiled; empty without them.
std::string dps_library_digest() { return CHUNKSIM_DPS_DIGEST; }

}  // namespace

PricingDigests pricing_digests(const cache::Root& root, std::optional<std::string_view> map_id) {
  const auto blob = [&](const char* name) { return digest_or_empty([&] { return cache::blob_source(name, root); }); };
  PricingDigests out;
  out.rates = blob(cache::kWikiRatesBlob);
  out.aliases = blob(cache::kAliasesBlob);
  out.recipes = blob(cache::kRecipesBlob);
  // The two task tables price methods as the rates do, so they are part of them.
  out.library = dps_library_digest() + blob(cache::kCourierBlob) + blob(cache::kBountyBlob);
  out.overrides = digest_or_empty([&] { return cache::overrides_source(root); });
  out.gathering = digest_or_empty([&] { return cache::gathering_source(root); });
  if (map_id) {
    out.map_overrides = digest_or_empty([&] { return cache::map_overrides_path(*map_id, root); });
    out.player = digest_or_empty([&] { return cache::player_source(*map_id, root).value_or(cache::player_path(*map_id, root)); });
  }
  return out;
}

Keys::Keys(const MapState& state, const Digests& digests) {
  add(stem_, "format", kFormat);
  add(stem_, "model", kDerivationModel);
  add(stem_, "chunkinfo", digests.chunkinfo);
  add(stem_, "tasks_map", digests.tasks_map);
  for (const Dict* branch :
       {state.rules, state.settings, state.manual_sections, state.manual_areas, state.manual_monsters,
        state.manual_equipment, state.backlogged_sources, state.max_skill, state.passive_skill,
        state.completed_challenges, state.checked_challenges, state.manual_tasks, state.backlog, state.active_tasks}) {
    json::dump(stem_, Value::of(branch), {.sort_keys = true});
    stem_ += ',';
  }
  stem_ += state.construction_locked ? "locked," : "open,";
  stem_ += state.unresolved_sections_open ? "open," : "shut,";
  if (state.slayer_locked) add(stem_, str(state.slayer_locked->monster), std::to_string(state.slayer_locked->level));
  stem_ = sha256(stem_);
}
std::string Keys::derivation(const Dict& unlocked) const { return key_of("derivation " + stem_ + " ", unlocked); }
std::string Keys::enrichment(const Dict& unlocked, const PricingDigests& pricing) const {
  std::string material = "enrichment " + stem_ + " " + kPricingModel + " ";
  for (const std::string* part : {&pricing.rates, &pricing.overrides, &pricing.map_overrides, &pricing.player,
                                  &pricing.library, &pricing.recipes, &pricing.aliases, &pricing.gathering})
    material += *part + ",";
  return key_of(std::move(material), unlocked);
}

std::string encode(const Derived& derived) { return pack(archive::pack(derived)); }
std::shared_ptr<const Derived> decode(std::string_view blob) {
  const auto raw = unpack(blob);
  if (!raw) return nullptr;
  auto out = std::make_shared<Derived>();
  auto arena = std::make_shared<Arena>();
  try {
    archive::Reader in(*raw, *arena);
    archive::io(in, *out);
    if (!in.done()) return nullptr;
  } catch (const archive::Malformed&) {
    return nullptr;
  }
  out->arena = std::move(arena);
  return out;
}

std::string encode(const Pricing& priced) {
  return pack(archive::pack(std::pair(priced.heuristics, priced.coverage)));
}
std::optional<Pricing> decode_pricing(std::string_view blob) {
  const auto raw = unpack(blob);
  if (!raw) return std::nullopt;
  Pricing out;
  Arena unused;  // rates are all plain numbers and names
  try {
    archive::Reader in(*raw, unused);
    archive::io(in, out.heuristics);
    archive::io(in, out.coverage);
    if (!in.done()) return std::nullopt;
  } catch (const archive::Malformed&) {
    return std::nullopt;
  }
  return out;
}

std::shared_ptr<const Derived> derive(const MapState& state, const Dict& unlocked, const Keys& keys, const Use& use) {
  const std::string key = keys.derivation(unlocked);
  if (!use.refresh)
    if (const auto blob = cache::read_derived(key, use.root))
      if (auto hit = decode(*blob)) return hit;
  auto derived = std::make_shared<const Derived>(chunksim::derive(state, unlocked));
  if (use.store) cache::write_derived(key, encode(*derived), use.root);
  return derived;
}

Pricing enrich(const std::function<Pricing()>& compute, const std::string& key, const Use& use) {
  if (!use.refresh)
    if (const auto blob = cache::read_derived(key, use.root))
      if (auto hit = decode_pricing(*blob)) return std::move(*hit);
  Pricing priced = compute();
  if (use.store) cache::write_derived(key, encode(priced), use.root);
  return priced;
}

RollCache::RollCache(const MapState& state, const Digests& digests, Behaviour behaviour, cache::Root root, bool carry_areas)
    : keys_(state, digests), behaviour_(behaviour), root_(std::move(root)), carry_(carry_areas) {}

std::shared_ptr<const Derived> RollCache::start(const MapState& state, const Dict& unlocked) {
  if (opening_ != nullptr) return opening_;
  if (behaviour_ == Behaviour::None) return std::make_shared<const Derived>(chunksim::derive(state, unlocked));
  return derive(state, unlocked, keys_, {.root = root_});
}

std::shared_ptr<const Derived> RollCache::rolled(const MapState& state, const Dict& unlocked, const Derived* before) {
  Carry carry;
  if (before != nullptr) carry = {&before->expanded, &before->challenges.valid};
  if (behaviour_ == Behaviour::None) return std::make_shared<const Derived>(chunksim::derive(state, unlocked, carry));
  const bool wanted = behaviour_ == Behaviour::All;
  if (before == nullptr) return derive(state, unlocked, keys_, {.root = root_, .store = wanted});
  const std::string key = keys_.derivation(unlocked);
  if (const auto blob = cache::read_derived(key, root_))
    if (auto hit = decode(*blob)) {
      if (wanted) pending_.emplace_back(key, "");
      return hit;
    }
  auto derived = std::make_shared<const Derived>(chunksim::derive(state, unlocked, carry));
  if (wanted) pending_.emplace_back(key, encode(*derived));
  return derived;
}

void RollCache::keep_only(std::size_t kept) {
  if (pending_.size() > kept) pending_.resize(kept);
}

void RollCache::keep_final(const Dict& unlocked, const Derived& derived) {
  for (const auto& [key, blob] : pending_)
    if (!blob.empty()) cache::write_derived(key, blob, root_);
  pending_.clear();
  if (behaviour_ == Behaviour::Extremities) cache::write_derived(keys_.derivation(unlocked), encode(derived), root_);
}

}  // namespace chunksim::derived_cache
