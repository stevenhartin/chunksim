#include "remote/api.hpp"

#include <curl/curl.h>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <memory>
#include <mutex>
#include <set>

#include "model/json.hpp"
#include "model/pycompat.hpp"
#include "model/rates.hpp"
#include "remote/pages.hpp"
#include "remote/text.hpp"

namespace chunksim::api {
namespace {

// **The wiki requires this and the rest of this module deliberately has no
// equivalent.** An anonymous `urlopen` to the OSRS wiki is answered with HTTP
// 403 - measured, not assumed - because it follows MediaWiki's user-agent
// policy, which asks automated clients to identify themselves and what they
// are. That is the *opposite* of the reason the Firebase and GitHub calls
// below send no `User-Agent`: there, urllib's default identifies neither the
// user nor this project, so adding one would only leak information. Here the
// information is what is being asked for, and withholding it fails the
// request. It names the project and its repository, and nothing about who is
// running it.
constexpr std::string_view kWikiUserAgent = "chunksim/0.1 (+https://github.com/stevenhartin/chunksim)";
// The installer asset a Windows build publishes, by convention. Matched
// case-insensitively against each asset's name; anything else in the release
// (source archives, other platforms) is ignored rather than offered.
constexpr std::string_view kInstallerSuffix = "-setup.exe";
// Where this project's own releases are published. A **fifth host**, and the
// only one that is about `chunksim` rather than about the game.
//
// **It has to be a public repository.** GitHub answers an unauthenticated
// request for a private one with 404 rather than 403, so an update check
// against a private repo cannot tell "no release yet" from "not allowed" - and
// the fix is not a token. A token shipped inside a distributed application is
// a published token, granting read access to everything the account owns.
//
// **`latest` excludes pre-releases and drafts, so this 404s while every
// published release is one.** That is not a fault to go looking for: it is the
// pre-release checkbox doing its job, and the update check correctly says
// nothing rather than offering a build its author marked as not ready.
// Measured against `v0.1.0` on 2026-08-14 - the release existed, its asset and
// digest were exactly right, and this endpoint still answered 404. Reading
// `/releases` and filtering would change that, and would need a channel
// setting to be worth having.
constexpr const char* kReleasesUrl = "https://api.github.com/repos/stevenhartin/chunksim/releases/latest";
// Where `MAP_TILE_URL`'s `{version}` comes from: the MediaWiki message
// Kartographer itself reads (`mw.message('kartographer-map-version')`),
// served raw. There is no index of renders anywhere - no `versions.json`, no
// directory listing - so this *is* the published answer rather than a
// workaround, and `?action=raw` returns the bare string and nothing else.
constexpr const char* kTileVersionUrl =
    "https://oldschool.runescape.wiki/w/MediaWiki:Kartographer-map-version?action=raw";
// gh-pages is upstream's default branch and where the live site is served
// from; `main` 404s.
const std::string kUpstream = "https://raw.githubusercontent.com/source-chunk/chunk-picker-v2/gh-pages/";
// The MediaWiki API's cap on `titles` for an anonymous caller.
constexpr std::size_t kTitlesPerRequest = 50;

Transport& transport() {
  static Transport held;
  return held;
}

std::size_t receive(char* data, std::size_t size, std::size_t count, void* into) {
  static_cast<std::string*>(into)->append(data, size * count);
  return size * count;
}

// **A timeout is a silence, not a total**, as a socket's is: ten megabytes on a slow line may take
// longer than the limit and is not late while bytes keep coming.
struct Stall {
  std::chrono::steady_clock::time_point moved = std::chrono::steady_clock::now();
  curl_off_t seen = 0;
  double limit = 0;
  bool expired = false;
};
int watch(void* watched, curl_off_t, curl_off_t down, curl_off_t, curl_off_t up) {
  auto& stall = *static_cast<Stall*>(watched);
  const auto now = std::chrono::steady_clock::now();
  if (down + up != stall.seen) {
    stall.seen = down + up;
    stall.moved = now;
  }
  stall.expired = std::chrono::duration<double>(now - stall.moved).count() > stall.limit;
  return stall.expired ? 1 : 0;
}

Reply over_the_network(const std::string& url, double timeout, bool wiki) {
  static std::once_flag started;
  std::call_once(started, [] { curl_global_init(CURL_GLOBAL_DEFAULT); });
  const std::unique_ptr<CURL, decltype(&curl_easy_cleanup)> held(curl_easy_init(), &curl_easy_cleanup);
  CURL* curl = held.get();
  Reply reply;
  if (curl == nullptr) return {Reply::Failure::Network, 0, {}, "no connection could be prepared"};
  Stall stall;
  stall.limit = timeout;
  curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
  curl_easy_setopt(curl, CURLOPT_PROTOCOLS_STR, "https");
  curl_easy_setopt(curl, CURLOPT_REDIR_PROTOCOLS_STR, "https");
  curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
  curl_easy_setopt(curl, CURLOPT_MAXREDIRS, 10L);
  curl_easy_setopt(curl, CURLOPT_PATH_AS_IS, 1L);
  curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
  curl_easy_setopt(curl, CURLOPT_ACCEPT_ENCODING, "");
  curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT_MS, std::max(1L, static_cast<long>(timeout * 1000)));
  if (wiki) curl_easy_setopt(curl, CURLOPT_USERAGENT, std::string(kWikiUserAgent).c_str());
  curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, &receive);
  curl_easy_setopt(curl, CURLOPT_WRITEDATA, &reply.body);
  curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
  curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, &watch);
  curl_easy_setopt(curl, CURLOPT_XFERINFODATA, &stall);
  const CURLcode code = curl_easy_perform(curl);
  curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &reply.status);
  long error = 0;
  curl_easy_getinfo(curl, CURLINFO_OS_ERRNO, &error);
  if (code == CURLE_OK) {
    if (reply.status < 200 || reply.status > 299) reply.failure = Reply::Failure::Http;
  } else if (stall.expired) {
    reply.failure = Reply::Failure::TimedOut;
  } else {
    reply.failure = Reply::Failure::Network;
    reply.reason = code == CURLE_COULDNT_RESOLVE_HOST ? "[Errno -2] Name or service not known"
                   : code == CURLE_OPERATION_TIMEDOUT ? "timed out"
                   : code == CURLE_COULDNT_CONNECT && error != 0
                       ? "[Errno " + std::to_string(error) + "] " + std::strerror(static_cast<int>(error))
                       : curl_easy_strerror(code);
  }
  return reply;
}

Reply ask(const std::string& url, double timeout, bool wiki) {
  return transport() ? transport()(url, timeout, wiki) : over_the_network(url, timeout, wiki);
}

// `doing` is the end of the sentence: `fetching map 'x'`.
std::string answered(const std::string& url, double timeout, const std::string& doing, bool wiki) {
  Reply reply = ask(url, timeout, wiki);
  switch (reply.failure) {
    case Reply::Failure::None: break;
    case Reply::Failure::Http: throw FetchError("HTTP " + std::to_string(reply.status) + " " + doing);
    case Reply::Failure::TimedOut: throw FetchError("timed out after " + py::general(timeout) + "s " + doing);
    case Reply::Failure::Network: throw FetchError("network error " + doing + ": " + reply.reason);
  }
  return std::move(reply.body);
}

const char* type_name(const Value& value) {
  static constexpr const char* kNames[] = {"NoneType", "bool", "int", "float", "str", "list", "dict"};
  return kNames[static_cast<std::size_t>(value.type)];
}

cache::Document json_object(const std::string& url, double timeout, const std::string& what, bool wiki = false,
                            bool may_be_missing = false) {
  const std::string body = answered(url, timeout, "fetching " + what, wiki);
  cache::Document out;
  Value payload;
  try {
    payload = json::parse(body, *out.arena);
  } catch (const json::Error& bad) {
    throw FetchError("malformed JSON for " + what + ": " + bad.what());
  }
  if (may_be_missing && payload.type == Value::Type::Null) throw FetchError("no such map: " + what.substr(4));
  if (payload.as_dict() == nullptr) throw FetchError("expected an object for " + what + ", got " + type_name(payload));
  out.data = payload.dict;
  return out;
}

std::string quoted(std::string_view text, std::string_view safe, bool plus) {
  static constexpr char kHex[] = "0123456789ABCDEF";
  std::string out;
  for (const char c : text) {
    const auto byte = static_cast<unsigned char>(c);
    if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || std::string_view("_.-~").contains(c) || safe.contains(c))
      out += c;
    else if (c == ' ' && plus)
      out += '+';
    else
      ((out += '%') += kHex[byte >> 4]) += kHex[byte & 15];
  }
  return out;
}
using Query = std::vector<std::pair<std::string, std::string>>;
std::string wiki_url(const Query& query) {
  std::string out = kWikiApiUrl;
  char joint = '?';
  for (const auto& [key, value] : query) {
    (((out += joint) += quoted(key, "", true)) += '=') += quoted(value, "", true);
    joint = '&';
  }
  return out;
}

// A list under `container[key]`, or empty - the API omits empty results.
const List& listing(const Value* container, std::string_view key) {
  static const List none;
  if (container == nullptr || container->as_dict() == nullptr) return none;
  const Value* found = get(*container->dict, key);
  return found != nullptr && found->as_list() != nullptr ? *found->list : none;
}
std::string text_of(const Value* value) { return value == nullptr ? "None" : value->is_str() ? str(value->s) : rates::py_str(*value); }

std::vector<std::string> paged(Query query, const char* list, const char* cursor, const std::string& what, double timeout) {
  std::vector<std::string> titles;
  const std::size_t plain = query.size();
  while (true) {
    const cache::Document payload = json_object(wiki_url(query), timeout, what, true);
    for (const Value& page : listing(get(*payload, "query"), list))
      if (page.as_dict() != nullptr) titles.push_back(text_of(get(*page.dict, "title")));
    const Value* next = get(mapping(*payload, "continue"), cursor);
    if (next == nullptr || next->type == Value::Type::Null) return titles;
    query.resize(plain);
    query.emplace_back(cursor, text_of(next));
  }
}

template <class Visit>
void batched(const std::vector<std::string>& titles, Visit&& visit) {
  for (std::size_t start = 0; start < titles.size(); start += kTitlesPerRequest) {
    const std::vector<std::string> batch(titles.begin() + static_cast<std::ptrdiff_t>(start),
                                         titles.begin() + static_cast<std::ptrdiff_t>(std::min(titles.size(), start + kTitlesPerRequest)));
    std::string joined;
    for (const std::string& title : batch) (joined += joined.empty() ? "" : "|") += title;
    visit(batch, joined);
  }
}

// Each requested title's text, followed through the renames the answer says it made: the wiki
// answers under the final title, and the caller knows only the one it asked for.
//
// Map each requested title onto its page content.
//
// `normalized` and `redirects` are the API's own record of what it did to
// each title, and following them backwards is what lets the result be keyed
// by what was asked for.
void read_contents(const Dict& payload, const std::vector<std::string>& requested, Pages& out) {
  const Value* query = get(payload, "query");
  std::map<std::string, std::string> resolved;
  for (const char* hop : {"normalized", "redirects"})
    for (const Value& entry : listing(query, hop))
      if (entry.as_dict() != nullptr && get(*entry.dict, "from") != nullptr && get(*entry.dict, "to") != nullptr)
        resolved[text_of(get(*entry.dict, "from"))] = text_of(get(*entry.dict, "to"));
  std::map<std::string, Sym> found;
  for (const Value& page : listing(query, "pages")) {
    if (page.as_dict() == nullptr) continue;
    const List& revisions = listing(&page, "revisions");
    if (revisions.empty() || revisions[0].as_dict() == nullptr) continue;
    const Value* content = get(mapping(mapping(*revisions[0].dict, "slots"), "main"), "content");
    if (content != nullptr && content->is_str()) found[text_of(get(*page.dict, "title"))] = content->s;
  }
  for (const std::string& title : requested) {
    std::string at = title;
    std::set<std::string> seen{at};
    for (auto next = resolved.find(at); next != resolved.end() && !seen.contains(next->second); next = resolved.find(at))
      seen.insert(at = next->second);
    if (const auto held = found.find(at); held != found.end()) out[intern(title)] = str(held->second);
  }
}

}  // namespace

void set_transport(Transport replacement) { transport() = std::move(replacement); }

std::string map_url(std::string_view map_id) {
  return "https://chunkpicker.firebaseio.com/maps/" + std::string(map_id) + ".json";
}
std::string slayer_sheet_url(std::string_view sheet) {
  return "https://docs.google.com/spreadsheets/d/1KR92OY-sK6I8wAAuFLt2TgLq-xadG7yA6Bzgb5YnVQM/gviz/tq?tqx=out:csv&sheet=" +
         quoted(sheet, "/", false);
}
std::string hiscores_url(std::string_view player) {
  return "https://secure.runescape.com/m=hiscore_oldschool/index_lite.json?player=" + quoted(py::strip(player), "/", false);
}

cache::Document fetch_map(std::string_view map_id, double timeout) {
  return json_object(map_url(map_id), timeout, "map " + py::repr(map_id), false, true);
}
cache::Document fetch_chunkinfo(double timeout) { return json_object(kChunkinfoUrl, timeout, "chunkinfo export"); }
cache::Document fetch_tasks_map(double timeout) { return json_object(kTasksMapUrl, timeout, "tasks map"); }
cache::Document fetch_hiscores(std::string_view player, double timeout) {
  if (py::strip(player).empty()) throw FetchError("no account name given");
  return json_object(hiscores_url(player), timeout, "hiscores for " + py::repr(py::strip(player)));
}
std::string fetch_map_tile_version(double timeout) {
  const auto version = wiki::map_tile_version(fetch_text(kTileVersionUrl, timeout, "map tile version", true));
  if (!version)
    throw FetchError(std::string("no tile version in ") + kTileVersionUrl +
                     " - the wiki's map page no longer embeds a tile URL; set CHUNKSIM_TILE_VERSION to pin one");
  return *version;
}

const std::string& page(const Pages& pages, std::string_view title) {
  static const std::string none;
  const Sym key = find_sym(title);
  const std::string* found = key == kNoSym ? nullptr : pages.find(key);
  return found == nullptr ? none : *found;
}
std::vector<std::string> fetch_wiki_page_titles(std::string_view prefix, double timeout) {
  return paged({{"action", "query"}, {"list", "allpages"}, {"apprefix", std::string(prefix)}, {"aplimit", "500"}, {"format", "json"}, {"formatversion", "2"}},
               "allpages", "apcontinue", "wiki page list for " + py::repr(prefix), timeout);
}
std::vector<std::string> fetch_wiki_transclusions(std::string_view name, double timeout) {
  return paged({{"action", "query"}, {"list", "embeddedin"}, {"eititle", std::string(name)}, {"einamespace", "0"}, {"eilimit", "500"}, {"format", "json"}, {"formatversion", "2"}},
               "embeddedin", "eicontinue", "pages using " + py::repr(name), timeout);
}
Pages fetch_wiki_pages(const std::vector<std::string>& titles, double timeout) {
  Pages out;
  batched(titles, [&](const std::vector<std::string>& batch, const std::string& joined) {
    const cache::Document payload = json_object(
        wiki_url({{"action", "query"}, {"prop", "revisions"}, {"rvprop", "content"}, {"rvslots", "main"}, {"redirects", "1"}, {"titles", joined}, {"format", "json"}, {"formatversion", "2"}}),
        timeout, std::to_string(batch.size()) + " wiki page(s)", true);
    read_contents(*payload, batch, out);
  });
  return out;
}
OMap<Sym> fetch_wiki_redirects(const std::vector<std::string>& titles, double timeout) {
  OMap<Sym> out;
  batched(titles, [&](const std::vector<std::string>& batch, const std::string& joined) {
    const cache::Document payload = json_object(
        wiki_url({{"action", "query"}, {"redirects", "1"}, {"titles", joined}, {"format", "json"}, {"formatversion", "2"}}),
        timeout, "redirects for " + std::to_string(batch.size()) + " title(s)", true);
    for (const Value& entry : listing(get(*payload, "query"), "redirects")) {
      if (entry.as_dict() == nullptr) continue;
      const Value *source = get(*entry.dict, "from"), *target = get(*entry.dict, "to");
      if (source != nullptr && source->is_str() && target != nullptr && target->is_str()) out[source->s] = target->s;
    }
  });
  return out;
}

Rows fetch_bucket(std::string_view query, double timeout) {
  Rows out;
  out.held = json_object(wiki_url({{"action", "bucket"}, {"format", "json"}, {"query", std::string(query)}}), timeout, "a bucket query", true);
  if (const Value* error = get(*out.held, "error"); error != nullptr && error->truthy())
    throw FetchError("bucket query refused: " + (error->is_str() ? str(error->s) : text::repr(*error)));
  const Value* rows = get(*out.held, "bucket");
  if (rows == nullptr || rows->as_list() == nullptr)
    throw FetchError(std::string("expected rows for a bucket query, got ") + type_name(rows == nullptr ? Value{} : *rows));
  for (const Value& row : *rows->list)
    if (row.as_dict() != nullptr) out.rows.push_back(row.dict);
  return out;
}

std::string fetch_text(const std::string& url, double timeout, const std::string& what, bool wiki) {
  std::string body = answered(url, timeout, "fetching " + what, wiki);
  if (py::utf8_replace(body) != body) throw FetchError("undecodable response for " + what);
  return body;
}
std::string fetch_bytes(const std::string& url, double timeout, const std::string& what, bool wiki) {
  std::string body = answered(url, timeout, "fetching " + what, wiki);
  if (body.empty()) throw FetchError("empty response fetching " + what);
  return body;
}

std::optional<Release> fetch_latest_release(double timeout) {
  const std::string doing = "checking for updates";
  const Reply reply = ask(kReleasesUrl, timeout, false);
  // A project that has published nothing yet answers 404, which is not a failure.
  if (reply.failure == Reply::Failure::Http && reply.status == 404) return std::nullopt;
  if (reply.failure == Reply::Failure::Http) throw FetchError("HTTP " + std::to_string(reply.status) + " " + doing);
  if (reply.failure == Reply::Failure::TimedOut) throw FetchError("timed out after " + py::general(timeout) + "s " + doing);
  if (reply.failure == Reply::Failure::Network) throw FetchError("network error " + doing + ": " + reply.reason);
  Arena arena;
  Value payload;
  try {
    payload = json::parse(reply.body, arena);
  } catch (const json::Error& bad) {
    throw FetchError("malformed JSON " + doing + ": " + bad.what());
  }
  if (payload.as_dict() == nullptr) throw FetchError("unexpected shape " + doing);
  const Value* tag = get(*payload.dict, "tag_name");
  if (tag == nullptr || !tag->is_str() || str(tag->s).empty()) throw FetchError("release carries no tag");
  const auto words = [](const Dict& from, const char* key) {
    const Value* held = get(from, key);
    return held != nullptr && held->is_str() ? str(held->s) : std::string();
  };
  Release out{str(tag->s).substr(str(tag->s).starts_with('v') ? 1 : 0), words(*payload.dict, "html_url"), {}};
  for (const Value& entry : listing(&payload, "assets")) {
    if (entry.as_dict() == nullptr) continue;
    const Value *name = get(*entry.dict, "name"), *url = get(*entry.dict, "browser_download_url"), *size = get(*entry.dict, "size");
    if (name == nullptr || !name->is_str() || url == nullptr || !url->is_str()) continue;
    if (!py::lower(str(name->s)).ends_with(kInstallerSuffix)) continue;
    out.installer = ReleaseAsset{str(name->s), str(url->s), size != nullptr && size->type == Value::Type::Int ? size->i : 0, words(*entry.dict, "digest")};
    break;
  }
  return out;
}

std::string fetch_section_overlay(std::string_view name, double timeout) {
  return fetch_bytes(kUpstream + "resources/section_overlays/" + std::string(name) + ".png", timeout, "section overlay " + std::string(name));
}
std::string fetch_skill_icon(std::string_view skill, double timeout) {
  return fetch_bytes(kUpstream + "resources/" + std::string(skill) + "_skill.png", timeout, std::string(skill) + " icon");
}
std::string fetch_ca_tier_icon(std::string_view tier, double timeout) {
  return fetch_bytes("https://oldschool.runescape.wiki/images/Combat_Achievements_-_" + std::string(tier) + "_tier_icon.png", timeout, std::string(tier) + " tier icon", true);
}
std::string fetch_stats_icon(double timeout) {
  return fetch_bytes("https://oldschool.runescape.wiki/images/Stats_icon.png", timeout, "stats icon", true);
}

}  // namespace chunksim::api
