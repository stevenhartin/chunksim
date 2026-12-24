// HTTP access to the chunk-picker database and the reference data around it.
//
// Four hosts, no credentials anywhere: the chunk-picker Firebase Realtime
// Database, upstream's `gh-pages` raw files, the OSRS wiki (its MediaWiki API and
// one rendered page), and one published Google Sheet. The web app reaches Firebase
// through the JS SDK, but the REST API exposes the same data and the database is
// world-readable, so a plain GET is enough.
//
// **The map tiles are a fifth host this module never calls.** `MAP_TILE_URL` is a
// template handed to the browser, which loads the tiles itself - see that
// constant for why keeping the bytes out of this process is a licence decision
// rather than an optimisation. The only request made on their behalf is
// `fetch_map_tile_version`, and that asks the wiki for a page of HTML.
//
// **`User-Agent` differs by host, and the two rules are not in tension.** The
// Firebase and GitHub calls send none: urllib's default identifies neither
// the user nor this project, and adding one would only publish information nobody
// asked for. The wiki calls send `WIKI_USER_AGENT`, because an anonymous request
// there is answered with HTTP 403 - it applies MediaWiki's user-agent policy,
// which asks automated clients to say what they are. Both rules come from the
// same principle: send what the endpoint needs to serve the request and nothing
// more about who is asking.
//
// The only module that touches the network; raises `FetchError`. Note that an
// unknown map comes back as HTTP 200 with a bare `null` rather than a 404, so
// that is the *only* "no such map" signal available.
//
// `urllib` is imported inside the two functions that fetch, not at module scope.
// `cache.py` imports this module for `map_url` alone, so every command paid
// `urllib.request`'s ~11ms import (it drags in `logging` and `traceback`) to reach
// one `str.format` - and only `fetch`/`chunkinfo` ever open a socket. Patching
// `urllib.request.urlopen` still works: the name is resolved on the module object
// at call time, which is what `tests/test_api.py` does.
#pragma once
#include <functional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "store/cache.hpp"

namespace chunksim::api {

// Anything that kept an answer from arriving, in words for the person who asked.
struct FetchError : std::runtime_error {
  using std::runtime_error::runtime_error;
};

// What a release calls its Windows installer, and `chunksim.iss` names it so.
inline constexpr std::string_view kInstallerSuffix = "-setup.exe";
inline constexpr double kDefaultTimeout = 30.0;
inline constexpr const char* kChunkinfoUrl =
    "https://raw.githubusercontent.com/source-chunk/chunk-picker-v2/gh-pages/chunkpicker-chunkinfo-export.json";
inline constexpr const char* kTasksMapUrl =
    "https://raw.githubusercontent.com/source-chunk/chunk-picker-v2/gh-pages/tasksMap.json";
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
inline constexpr const char* kReleasesUrl = "https://api.github.com/repos/stevenhartin/chunksim/releases/latest";
// Where `MAP_TILE_URL`'s `{version}` comes from: the MediaWiki message
// Kartographer itself reads (`mw.message('kartographer-map-version')`),
// served raw. There is no index of renders anywhere - no `versions.json`, no
// directory listing - so this *is* the published answer rather than a
// workaround, and `?action=raw` returns the bare string and nothing else.
inline constexpr const char* kTileVersionUrl =
    "https://oldschool.runescape.wiki/w/MediaWiki:Kartographer-map-version?action=raw";
inline constexpr const char* kWikiApiUrl = "https://oldschool.runescape.wiki/api.php";
// The tab holding assignment sizes, ordinary and extended, per master.
inline constexpr const char* kTaskLengthsTab = "Task Lengths";

// What came back, or why nothing did.
struct Reply {
  enum class Failure { None, Http, TimedOut, Network };
  Failure failure = Failure::None;
  long status = 200;
  std::string body;
  std::string reason;  // a network failure's
};
// How a request is made. `wiki` is whether to say who is asking.
using Transport = std::function<Reply(const std::string& url, double timeout, bool wiki)>;
// Answers every request from `transport` instead of the network; an empty one puts the network back.
void set_transport(Transport transport);

// Return the REST endpoint holding `map_id`'s state.
std::string map_url(std::string_view map_id);
// The CSV export endpoint for one tab of a published Google Sheet.
//
// KodakKid3's OSRS Slayer Spreadsheet, published to the web, read as CSV.
std::string slayer_sheet_url(std::string_view sheet = "Mob Data");
// The hiscores endpoint for one account name.
//
// The official Old School hiscores, which answer for any account by name.
//
// **No `User-Agent`**, for the reason Firebase and GitHub get none: the
// endpoint is public and unauthenticated, so a header would only publish
// something nobody asked for. It is also the one endpoint here that takes a
// *person's* name, which is the more reason to send nothing else about them.
std::string hiscores_url(std::string_view player);

// Return the live state for `map_id`.
//
// No custom headers are sent: urllib's default User-Agent identifies neither
// the user nor this project, so setting one would only add information.
cache::Document fetch_map(std::string_view map_id, double timeout = kDefaultTimeout);
// Return upstream's chunk/section/challenge reference data (~10MB, static).
cache::Document fetch_chunkinfo(double timeout = kDefaultTimeout);
// Return upstream's task-name <-> `t_N` id interning table.
cache::Document fetch_tasks_map(double timeout = kDefaultTimeout);
// One account's hiscores, or `FetchError`.
//
// **An unknown name is an HTTP 404**, unlike Firebase's `null`, so this is
// the one fetch here whose "does not exist" is the transport's own answer.
// That is worth saying because it is the error a *user* will see most: they
// typed a name.
cache::Document fetch_hiscores(std::string_view player, double timeout = kDefaultTimeout);
// The current map-tile render, read from the wiki message that names it.
//
// **The only request this project makes on the tiles' behalf**, and it is
// for a dozen bytes of text rather than for artwork - the tiles themselves
// the browser fetches directly.
//
// A wiki URL, so it sends `WIKI_USER_AGENT` like every other call to that
// host; the tile CDN behind it 403s an anonymous client too, but that is the
// browser's request to make and browsers always identify themselves.
//
// Raises `FetchError` when the message cannot be read *or* when it does not
// look like a version, because both leave the caller in the same position -
// holding nothing usable - and a message page that starts returning an error
// document would otherwise become a version string made of HTML.
std::string fetch_map_tile_version(double timeout = kDefaultTimeout);

// Wikitext by the title it was asked for, in the order asked.
using Pages = OMap<std::string>;
const std::string& page(const Pages& pages, std::string_view title);  // empty where there is none
// Every wiki page whose title starts with `prefix`.
//
// Walks `list=allpages` through its `continue` cursor, so the ~500 money
// making guides come back in one call rather than one per page.
std::vector<std::string> fetch_wiki_page_titles(std::string_view prefix, double timeout = kDefaultTimeout);
// Every article-namespace page that transcludes `template`.
//
// The counterpart to `fetch_wiki_page_titles` for data held in a template
// rather than under a title prefix: `{{Prayer info}}` is invoked by 193
// remains pages whose names have nothing in common, so a prefix walk cannot
// find them and a hardcoded list would go stale silently.
//
// `einamespace=0` keeps it to articles - the template's own documentation and
// the sandbox copies transclude it too and carry no data.
std::vector<std::string> fetch_wiki_transclusions(std::string_view name, double timeout = kDefaultTimeout);
// Return `{requested title: wikitext}` for each of `titles`.
//
// Batched at `WIKI_TITLES_PER_REQUEST`, and keyed by the title the *caller*
// asked for rather than the one the API answered with. MediaWiki normalises
// titles and follows redirects, so `Dragon Slayer` comes back as
// `Dragon Slayer I`; keying on the response would silently drop every title
// that needed either, which is the whole join for those quests. A page that
// does not exist is simply absent.
Pages fetch_wiki_pages(const std::vector<std::string>& titles, double timeout = kDefaultTimeout);
// `{asked-for title: the page it redirects to}`, for the ones that do.
//
// **Upstream's item names lag the wiki's, and a rename reads as a missing
// method.** `Bronze javelin heads` was renamed to `Bronze javelin tips` in
// the Sailing pre-release of 5 November 2025; the wiki moved the page and
// left a redirect, the chunk export still says `heads`, and
// `recipe_rates`' exact join simply found nothing. `Adamant bolts (unf)`
// is the same failure over a *space*, against `Adamant bolts(unf)`.
//
// Asked in the **forward** direction - "what does this name resolve to" -
// which is what makes it cheap. The reverse (`prop=redirects` over every
// recipe page) is complete but wasteful: measured, 100 recipe pages carry
// 1,000 redirects and page past `rdlimit=max`, so the whole corpus is
// ~26,000 aliases to recover the nineteen names anything actually asks for.
//
// Titles that exist, do not exist, or are merely normalised are all absent
// from the result: only a real redirect is an answer here. Batched at
// `WIKI_TITLES_PER_REQUEST` like `fetch_wiki_pages`.
OMap<Sym> fetch_wiki_redirects(const std::vector<std::string>& titles, double timeout = kDefaultTimeout);

struct Rows {
  cache::Document held;  // owns what `rows` points at
  std::vector<const Dict*> rows;
};
// Run one Bucket query against the wiki and return its rows.
//
// Bucket is the wiki's own structured-data extension - `{{Recipe}}`,
// `{{Mmgtable}}` and the quest infoboxes all write into it - so one request
// answers what would otherwise be a page fetch and a wikitext parse per item.
// `bucket('recipe').select('page_name','production_json').where('uses_skill','Herblore').limit(5000).run()`
// returns every Herblore recipe with its level, experience, materials and
// tick cost.
//
// **A failed query is HTTP 200 with an `error` key**, which is the same trap
// as Firebase answering an unknown map with a bare `null`: read the status
// only and a typo in a field name parses as "this skill has no recipes". So
// the key is checked explicitly and raised as a `FetchError`.
Rows fetch_bucket(std::string_view query, double timeout = kDefaultTimeout);
// Fetch `url` as text.
//
// The sibling of `_fetch_json_object` for a body that is not JSON - the
// slayer spreadsheet's CSV export, and the wiki's rendered map page. Same
// four failure conversions, and no shape validation to do beyond decoding.
//
// `wiki` sends `WIKI_USER_AGENT`, for the same reason `_fetch_json_object`
// has the flag: the sheet is a Google export that wants no header and the
// wiki answers an anonymous client with a 403.
std::string fetch_text(const std::string& url, double timeout, const std::string& what, bool wiki = false);
std::string fetch_bytes(const std::string& url, double timeout, const std::string& what, bool wiki = false);

// A downloadable file attached to a release.
struct ReleaseAsset {
  std::string name, url;
  std::int64_t size = 0;
  // `sha256:<hex>` as GitHub reports it, or `None` for an older release that
  // predates the field. **`None` means the installer path refuses to run**:
  // an executable this project is about to launch is not something to take
  // on the strength of the transport alone.
  std::string digest;  // empty where the release states none
};
// The newest published release, as the update check needs it.
struct Release {
  std::string version, url;
  std::optional<ReleaseAsset> installer;
};
// The newest published release, or `None` if there are none yet.
//
// `None` is an ordinary answer, not a failure: a repository with no releases
// answers 404, and so does a private one - which is why `RELEASES_URL` says
// the repository has to be public. Everything else raises `FetchError`, and
// **every caller is expected to swallow it**. An update check that interrupts
// someone to say it could not run is worse than one that quietly does not.
//
// No custom headers, like every other public endpoint here. urllib's default
// User-Agent satisfies GitHub's requirement that API requests carry one, and
// it says nothing about who is asking.
std::optional<Release> fetch_latest_release(double timeout = kDefaultTimeout);

// The OSRS wiki's cartography tiles, which the browser loads **directly**.
//
// **This project never fetches, stores or serves a tile.** The template is
// handed to the page and the page puts it in an `<img>`, so the bytes go from
// the wiki's CDN to the user's browser cache and touch nothing here. That is
// deliberate and it is about the licence: the tiles are CC BY-NC-SA 3.0 and
// this project is GPL-3.0, so caching them in `cache/` or serving them off
// `127.0.0.1` would make this a redistributor of NonCommercial artwork. The
// relicense from MIT changed nothing here and could not: a NonCommercial
// clause is an added restriction, which GPL-3.0 forbids outright.
// Pointing at them makes it a page with a picture on it, which is what every
// other site embedding a map is.
//
// `{version}` is `MAP_TILE_VERSION_URL`'s answer; `{map_id}` selects a tile
// set (see `MAP_TILE_MAP_ID`); `{z}` is -3..3 with `256 / 2**z` game tiles per
// 256px tile, so **z=2 is exactly one chunk per tile**; `{plane}` is the
// floor, 0..3; and `{x}`/`{y}` are the tile indices, y counting *northward*
// like the game's own coordinates rather than downward like an image row.
//
// Both halves are `wgKartographerDataConfig`'s own `baseTileURL` and
// `tileURLFormat`, read off a page that embeds a map. Kartographer writes the
// y as `{-y}` because Leaflet counts rows downward and this scheme does not;
// nothing here has a Leaflet to undo, so it is a plain `{y}`.
inline constexpr const char* kMapTileUrl =
    "https://maps.runescape.wiki/osrs/versions/{version}/tiles/rendered/{map_id}/{z}/{plane}_{x}_{y}.png";
// **`-1` is "Full Map", and it is the whole point of using this tiling.**
// `0` is the surface alone; `-1` is every rendered region including the 219
// named dungeons, instances and boss rooms - and where the two overlap the
// tiles are *byte-identical* (checked by hash on Lumbridge, Varrock and Al
// Kharid), so there is nothing to trade away. It is also what the wiki's own
// `World_map` page asks for. That single change takes the chunks this project
// can draw from 1,176 to 1,905 of the export's 1,919 numeric ids.
inline constexpr int kMapTileMapId = -1;
// The credit the page shows beside the map. CC BY-NC-SA 3.0 asks for
// attribution, and this is the whole of what that costs when you link rather
// than copy.
inline constexpr const char* kMapTileAttribution = "Map tiles © OSRS Wiki (CC BY-NC-SA 3.0)";

// One section mask: a 192x192 1-bit PNG, `name` being `<chunk>-<section>`.
//
// The mask's opaque pixels are the section - a `tRNS` chunk makes grey 0
// transparent, which is what lets upstream composite several of them onto
// one square. Whoever draws it is relying on that, so it is recorded here
// rather than only in the JavaScript that depends on it.
//
// The per-section masks the GUI shades a split chunk with, and the skill
// icons the tasks panel labels rows with. Same artwork argument as the world
// map, and the same answer: fetched, never committed. **One file at a time
// and only when asked** - there are 1,534 masks and a chunk has a handful of
// sections, so anything eager here would spend 14MiB to draw one square.
std::string fetch_section_overlay(std::string_view name, double timeout = kDefaultTimeout);
// One skill's icon, as upstream names them (`Attack_skill.png`).
std::string fetch_skill_icon(std::string_view skill, double timeout = kDefaultTimeout);
// One Combat Achievement tier badge (`easy` ... `grandmaster`).
//
// The wiki, not upstream, so it carries `WIKI_USER_AGENT` - an anonymous
// request for one of these is answered with HTTP 403 (measured).
//
// The six Combat Achievement tier badges, from the wiki rather than from
// upstream - source-chunk ships no icon for them. ~300 bytes each, and the
// **wiki**, so this is the one image fetch that needs `WIKI_USER_AGENT`.
std::string fetch_ca_tier_icon(std::string_view tier, double timeout = kDefaultTimeout);
// The Stats tab's own icon, which labels the button that opens the skills
// panel. The wiki again, for the same reason as the tier badges - upstream
// ships icons for the twenty-four skills and nothing standing for all of
// them - and so under `WIKI_USER_AGENT` too.
std::string fetch_stats_icon(double timeout = kDefaultTimeout);

}  // namespace chunksim::api
