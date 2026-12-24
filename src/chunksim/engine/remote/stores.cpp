// What a shop charges, and in what currency.
//
// **The last thing in this project that was free and should not have been.**
// `estimate._route_hours` prices a shop route at zero seconds on the grounds that
// buying is instant, which is true of the transaction and false of the money. It
// was harmless while the estimator only asked for one abyssal whip; it became the
// dominant error the moment Construction was priced, because a build is a stack
// of bought planks and a menagerie steel dragon reads `Coins x 10,000,000`.
//
// The export knows which shops stock what (`shopItems`, 435 shops, 4,163 pairs)
// and nothing about prices. The wiki's `storeline` Bucket has both, plus the one
// field that turns out to matter most:
//
//     bucket('storeline')
//       .select('sold_by','sold_item','store_sell_price','store_currency')
//       .limit(5000).offset(0).run()
//
// **`store_currency` is why this is not just a price list.** 4,438 of the 6,326
// lines are priced in coins, 126 in Tokkul, and the rest in points, trading
// sticks, castle wars tickets and half a dozen other things nobody converts into
// gold. A single "price" column would have said an obsidian weapon costs 375 and
// let it be bought with the gold rate.
//
// **The API caps a query at 5,000 rows whatever `limit` says**, so this pages
// with `offset`; two requests cover the table. Measured against the export: 403
// of 435 shops join exactly on name, and 3,798 of 4,163 shop-item pairs get a
// price - the misses are shops the wiki writes differently (`Al-Kharid General
// Store`) and stock the wiki does not list.
//
// `store_sell_price` is what the *player pays*, already multiplied out - the
// `store_sell_multiplier` beside it is the percentage of item value that produced
// it, not a factor still to apply. Checked against Toktz-xil-ul, which reads
// `sell=375 buy=37` and costs 375 Tokkul in game.
//
// **`store_stock` and `restock_time` are the same row, and pricing without them
// was the next thing this was free about.** A price alone says what one unit
// costs; it says nothing about how many a world has at once or how long the
// shelf takes to refill, and a chunk account cannot assume a private shop the
// way an ordinary money-making guide can. Confirmed live against the two shapes
// that matter: Toci's Gem Store's uncut ruby reads `store_stock: "1"`,
// `restock_time: "36000"` - the wiki's own page states "1 in stock" and "6h
// restock", and `36000 * 0.6 = 21600` seconds is exactly six hours. Lumbridge
// General Store's knife reads `stock: "5"`, `restock_time: "100"` - sixty
// seconds, the ordinary general-store restock everyone remembers. `restock_time`
// is ticks, like every other duration this project reads off the wiki; **it is
// never coins-per-hour or any other rate**, so it converts with a flat `* 0.6`
// and nothing else. A stock string Bucket does not hand back as a plain integer
// ("inf", "∞", or missing) means the module cannot say - `costing/estimate.py`'s
// `_route_hours` treats that as unconstrained, the same as a shop the scrape
// never reached at all.
//
// Pure parsing; `remote/api.py` fetches.
#include <algorithm>
#include <cmath>

#include "model/pycompat.hpp"
#include "remote/pages.hpp"
#include "remote/text.hpp"

namespace chunksim::stores {
namespace {
// `Module:StoreLine` writes a tick count for a real restock timer and the
// literal string `"N/A"` for an unlimited-stock item (`if stock=='inf' then
// restock='N/A' end`) - so anything that does not parse as a plain number is
// "the module has no timer to give", read as unknown rather than instant.
constexpr double kTickSeconds = 0.6;
}

// One page of the storeline table.
std::string store_query(std::size_t offset) {
  return "bucket('storeline').select('sold_by','sold_item','store_stock','restock_time','store_sell_price','store_currency').limit(" +
         std::to_string(kPageSize) + ").offset(" + std::to_string(offset) + ").run()";
}

// `{item: what a sawmill charges to make it}`, from `SAWMILL_PAGE`.
//
// Keyed by the **output** - `Mahogany plank`, not `Mahogany logs` - because
// that is what the export's `Process mahogany logs` challenge produces and
// so what a caller has in hand when it needs the fee.
//
// Always coins: the sawmill takes nothing else. Kept as a `ShopPrice` anyway
// so the currency travels with the number and one rate table serves both.
OMap<costing::ShopPrice> parse_conversion_fees(std::string_view text) {
  // The fee inside `{{coins|1500}}`, which is how the wiki writes a price in
  // running text rather than in a store table.
  static const text::Regex cost("([\\d,]+(?:\\.\\d+)?)");
  OMap<costing::ShopPrice> out;
  const std::string_view table = wikitable::table_with(text, {"Cost"});
  const auto body = wikitable::rows(table);
  if (body.empty()) return out;
  const std::size_t width = wikitable::common_width(body);
  const auto at_item = wikitable::column_index(table, {"item"}, width), at_cost = wikitable::column_index(table, {"cost"}, width);
  if (!at_item || !at_cost) return out;
  for (const auto& cells : body) {
    if (cells.size() <= std::max(*at_item, *at_cost)) continue;
    const std::string item = wikitable::name_in(cells[*at_item]);
    if (const auto found = cost.search(cells[*at_cost]); found && !item.empty()) out[intern(item)] = {text::must((*found)[1]), intern("Coins"), {}, {}};
  }
  return out;
}

// `{shop: {item: ShopPrice}}`, cheapest kept when a shop lists an item twice.
//
// A shop can stock the same item at two prices - `TzHaar-Hur-Tel's Equipment
// Store` lists Toktz-xil-ul at 375 and at 325 - and the cheaper is the one a
// buyer would pay.
//
// A row with no price is dropped rather than treated as free: "the wiki does
// not say" and "it costs nothing" are the distinction this module exists to
// preserve.
//
// What one shop charges for one item, in whatever it charges.
//
// `stock` and `restock_seconds` are `None` for every hand-curated entry
// (`heuristics.DEFAULT_SHOP_PRICES`, `conversion_fees`) and for anything
// `parse_storelines` could not read a plain figure for - meaning *unknown*,
// not *unlimited*, but `costing/estimate.py` treats the two the same way:
// with nothing to gate on, a route stays ungated rather than refused on a
// guess.
OMap<OMap<costing::ShopPrice>> parse_storelines(const BucketRows& rows) {
  OMap<OMap<costing::ShopPrice>> out;
  for (const Dict* row : rows) {
    const Value *shop = get(*row, "sold_by"), *item = get(*row, "sold_item"), *currency = get(*row, "store_currency");
    const auto price = text::loose_number(get(*row, "store_sell_price"));
    if (shop == nullptr || !shop->is_str() || item == nullptr || !item->is_str() || !price || *price < 0) continue;
    costing::ShopPrice entry{*price, intern(currency != nullptr && currency->is_str() ? py::strip(str(currency->s)) : std::string_view{}), {}, {}};
    // `store_stock` as a plain count, or `None` for `"inf"`/`"∞"`/junk.
    //
    // `_number` reads `"inf"` as a real `float('inf')` - Python's own parser,
    // not the wiki's - so it has to be caught before `int()` sees it and raises
    // `OverflowError` rather than the "unknown" this is supposed to mean.
    //
    // `restock_time` ticks to seconds, or `None` where it names no timer.
    // Stock is a count or it is `inf`, which is a shop that never runs out rather than a number of things.
    if (const auto stock = text::loose_number(get(*row, "store_stock")); stock && std::isfinite(*stock) && *stock == std::trunc(*stock)) entry.stock = stock;
    if (const auto restock = text::loose_number(get(*row, "restock_time")); restock && std::isfinite(*restock)) entry.restock_seconds = *restock * kTickSeconds;
    OMap<costing::ShopPrice>& sold = out[shop->s];
    if (const costing::ShopPrice* standing = sold.find(item->s); standing == nullptr || entry.price < standing->price) sold[item->s] = entry;
  }
  return out;
}

}  // namespace chunksim::stores
