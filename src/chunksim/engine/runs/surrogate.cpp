#include "runs/surrogate.hpp"

#include <algorithm>

namespace chunksim::runs::surrogate {
namespace {

// A roll past this many hours changes what the ones after it cost.
constexpr double kBigHours = 25.0;
// Fewer samples than this and a chunk is not guessed at, whatever they say.
constexpr std::size_t kMinSamples = 2;

Guess summary(std::vector<double> values) {
  std::ranges::sort(values);
  const std::size_t half = values.size() / 2;
  const double median = values.size() % 2 == 1 ? values[half] : (values[half - 1] + values[half]) / 2;
  return {median, values.front(), values.back(), values.size()};
}

// The chunks that once cost more than that, by name.
std::vector<Sym> big_chunks(const std::vector<Sample>& samples) {
  OMap<bool> big;
  for (const Sample& sample : samples)
    if (sample.added > kBigHours) big[sample.chunk] = true;
  std::vector<Sym> out;
  for (const auto& [chunk, _] : big) out.push_back(chunk);
  std::ranges::sort(out, {}, [](Sym chunk) -> const std::string& { return str(chunk); });
  return out;
}

}  // namespace

Verdict Guess::verdict(double limit) const {
  if (samples < kMinSamples) return Verdict::Uncertain;
  return low > limit ? Verdict::Over : high <= limit ? Verdict::Under : Verdict::Uncertain;
}

Table::Table(const std::vector<Sample>& samples) : big_(big_chunks(samples)) {
  OMap<std::map<std::vector<Sym>, std::vector<double>>> contexts;
  OMap<std::vector<double>> chunks;
  for (const Sample& sample : samples) {
    std::vector<Sym> context;
    for (const Sym chunk : big_)
      if (std::ranges::contains(sample.held, chunk)) context.push_back(chunk);
    contexts[sample.chunk][std::move(context)].push_back(sample.added);
    chunks[sample.chunk].push_back(sample.added);
  }
  for (const auto& [chunk, found] : contexts)
    for (const auto& [context, values] : found) by_context_[chunk][context] = summary(values);
  for (const auto& [chunk, values] : chunks) by_chunk_[chunk] = summary(values);
}

std::optional<Guess> Table::lookup(Sym chunk, const Dict& held) const {
  std::vector<Sym> context;
  for (const Sym big : big_)
    if (held.contains(big)) context.push_back(big);
  if (const auto* contexts = by_context_.find(chunk))
    if (const auto found = contexts->find(context); found != contexts->end()) return found->second;
  const Guess* found = by_chunk_.find(chunk);
  return found != nullptr ? std::optional(*found) : std::nullopt;
}

std::vector<Sample> samples_from(const std::vector<Sym>& base, const std::vector<Sym>& rolled,
                                 const std::vector<double>& added, const std::vector<int>& guessed) {
  std::vector<Sym> held = base;
  std::vector<Sample> out;
  for (std::size_t i = 0; i < rolled.size(); ++i) {
    if (i + 1 < added.size() && !std::ranges::contains(guessed, static_cast<int>(i + 1)))
      out.push_back({rolled[i], held, added[i + 1]});
    held.push_back(rolled[i]);
  }
  return out;
}

}  // namespace chunksim::runs::surrogate
