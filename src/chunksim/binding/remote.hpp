#pragma once
#include <nanobind/nanobind.h>
#include <nanobind/stl/function.h>
#include <nanobind/stl/pair.h>
#include <nanobind/stl/vector.h>

#include "binding/convert.hpp"
#include "costing/inputs.hpp"
#include "remote/pages.hpp"
#include "remote/text.hpp"

// `chunksim._engine.remote`: the outbound calls, and what each page is read into.
namespace chunksim::binding {

// A Python stand-in for the network: `(url, timeout, wiki)` to the bytes that came back, a status
// for a refusal, `None` for a timeout, or a string saying what else went wrong.
inline void use_transport(nb::object answer) {
  if (answer.is_none()) return api::set_transport({});
  api::set_transport([answer = std::move(answer)](const std::string& url, double timeout, bool wiki) {
    nb::gil_scoped_acquire hold;
    const nb::object said = answer(url, timeout, wiki);
    api::Reply reply;
    if (nb::isinstance<nb::bytes>(said)) {
      const auto body = nb::cast<nb::bytes>(said);
      reply.body.assign(body.c_str(), body.size());
    } else if (said.is_none()) {
      reply.failure = api::Reply::Failure::TimedOut;
    } else if (nb::isinstance<nb::int_>(said)) {
      reply.failure = api::Reply::Failure::Http;
      reply.status = nb::cast<long>(said);
    } else {
      reply.failure = api::Reply::Failure::Network;
      reply.reason = nb::cast<std::string>(said);
    }
    return reply;
  });
}

inline nb::dict tally(const Tally& found) {
  nb::dict out;
  for (const auto& [name, counts] : found) out[name.c_str()] = nb::make_tuple(counts.first, counts.second);
  return out;
}
inline nb::dict counted(const Counts& found) {
  nb::dict out;
  for (const auto& [name, count] : found) out[name.c_str()] = count;
  return out;
}
inline nb::object document(const cache::Document& held) { return from_value(Value::of(held.data)); }

// A fetch with the GIL let go, so one slow host does not stop a server's other threads.
template <class F>
auto online(F&& fetch) {
  const nb::gil_scoped_release free;
  return fetch();
}

inline void bind_remote(nb::module_& m) {
  auto r = m.def_submodule("remote");
  nb::exception<api::FetchError>(r, "FetchError");
  r.def("use_transport", &use_transport, nb::arg("answer").none());
  const auto timed = nb::arg("timeout") = api::kDefaultTimeout;
  r.def("fetch_map", [](const std::string& id, double timeout) { return document(online([&] { return api::fetch_map(id, timeout); })); }, nb::arg("map_id"), timed);
  r.def("fetch_chunkinfo", [](double timeout) { return document(online([&] { return api::fetch_chunkinfo(timeout); })); }, timed);
  r.def("fetch_tasks_map", [](double timeout) { return document(online([&] { return api::fetch_tasks_map(timeout); })); }, timed);
  r.def("fetch_map_tile_version", [](double timeout) { return online([&] { return api::fetch_map_tile_version(timeout); }); }, timed);
  const auto image = [](const std::string& bytes) { return nb::bytes(bytes.data(), bytes.size()); };
  r.def("fetch_section_overlay", [image](const std::string& name, double timeout) { return image(online([&] { return api::fetch_section_overlay(name, timeout); })); }, nb::arg("name"), timed);
  r.def("fetch_skill_icon", [image](const std::string& skill, double timeout) { return image(online([&] { return api::fetch_skill_icon(skill, timeout); })); }, nb::arg("skill"), timed);
  r.def("fetch_ca_tier_icon", [image](const std::string& tier, double timeout) { return image(online([&] { return api::fetch_ca_tier_icon(tier, timeout); })); }, nb::arg("tier"), timed);
  r.def("fetch_stats_icon", [image](double timeout) { return image(online([&] { return api::fetch_stats_icon(timeout); })); }, timed);
  // `(the account's own name, experience by skill)`.
  r.def("fetch_hiscores", [](const std::string& player, double timeout) {
    const cache::Document page = online([&] { return api::fetch_hiscores(player, timeout); });
    nb::dict xp;
    for (const auto& [skill, total] : hiscores::parse(*page)) xp[text_of(skill)] = total;
    return nb::make_tuple(hiscores::account_name(*page), xp);
  }, nb::arg("player"), timed);
  r.def("fetch_latest_release", [](double timeout) -> nb::object {
    const auto found = online([&] { return api::fetch_latest_release(timeout); });
    if (!found) return nb::none();
    nb::dict out;
    out["version"] = found->version;
    out["url"] = found->url;
    out["installer"] = nb::none();
    if (found->installer) {
      nb::dict asset;
      asset["name"] = found->installer->name;
      asset["url"] = found->installer->url;
      asset["size"] = found->installer->size;
      asset["digest"] = found->installer->digest.empty() ? nb::object(nb::none()) : nb::object(nb::str(found->installer->digest.c_str()));
      out["installer"] = asset;
    }
    return out;
  }, timed);
  r.attr("MAP_TILE_URL") = api::kMapTileUrl;
  r.attr("MAP_TILE_MAP_ID") = api::kMapTileMapId;
  r.attr("MAP_TILE_ATTRIBUTION") = api::kMapTileAttribution;
  r.attr("DEFAULT_TIMEOUT") = api::kDefaultTimeout;
  r.attr("WIKI_API_URL") = api::kWikiApiUrl;
  r.attr("RELEASES_URL") = api::kReleasesUrl;
  r.attr("INSTALLER_ASSET_SUFFIX") = api::kInstallerSuffix;
  r.attr("MAP_TILE_VERSION_URL") = api::kTileVersionUrl;
  r.attr("CHUNKINFO_URL") = api::kChunkinfoUrl;
  r.attr("TASKS_MAP_URL") = api::kTasksMapUrl;
  r.def("parse_amount", [](const std::string& raw) { return wiki::parse_amount(raw); });
  r.def("scrape", [](const ChunkInfo& info, nb::object say, double timeout) {
    Arena arena;
    const scrape::Result found = scrape::scrape(info, arena, timeout, [&say](const std::string& step) { say(step); });
    return nb::make_tuple(from_value(Value::of(found.config)), tally(found.coverage), tally(found.sources), counted(found.counts), found.sheet_error, found.summary());
  }, nb::arg("info"), nb::arg("say"), timed);
  r.def("scrape_recipes", [](double timeout) {
    Arena arena;
    return from_value(Value::of(online([&] { return scrape::scrape_recipes(arena, timeout); })));
  }, timed);
  r.def("unjoined_outputs", [](const ChunkInfo& info, nb::handle recipes) {
    Arena arena;
    return scrape::unjoined_outputs(info, costing::recipes_from(dict_arg(recipes, arena)));
  });
  r.def("gather_tables", [](nb::object say, double timeout) {
    Arena arena;
    const auto found = gathering_pages::build_tables(arena, timeout, [&say](const std::string& step) { say(step); });
    return nb::make_tuple(from_value(Value::of(found.data)), found.curves, found.curve_pages, found.actions, found.action_skills);
  }, nb::arg("say"), timed);
  r.def("courier_tables", [](double timeout) {
    Arena arena;
    return from_value(courier_page::build_tables(timeout).as_dict(arena));
  }, timed);
  r.def("bounty_tables", [](double timeout) {
    Arena arena;
    return from_value(bounty_page::build_tables(timeout).as_dict(arena));
  }, timed);
  r.def("disagreements", [](nb::handle scraped, nb::handle overrides) {
    Arena arena;
    return scrape::disagreements(dict_arg(scraped, arena), dict_arg(overrides, arena));
  });
}

}  // namespace chunksim::binding
