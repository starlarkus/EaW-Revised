#include "eawr/sim/galactic/story_order.hpp"

#include <array>
#include <limits>
#include <optional>
#include <utility>

namespace eawr::sim::galactic::story {
namespace {

constexpr std::array<std::uint32_t, 256> crc_table() {
    std::array<std::uint32_t, 256> table{};
    for (std::uint32_t i = 0; i < table.size(); ++i) {
        std::uint32_t value = i;
        for (int bit = 0; bit < 8; ++bit) value = (value & 1U) != 0 ? 0xEDB88320U ^ (value >> 1U) : value >> 1U;
        table[i] = value;
    }
    return table;
}
constexpr auto crc_lookup = crc_table();

// WST-99: a table starts with 8 buckets and grows eightfold while it has fewer than 512, then doubles.
constexpr std::size_t initial_buckets = 8;
constexpr std::size_t eightfold_below = 512;

// WST-99: the spread of a key that picks its bucket (the low bits select the bucket; the bucket count is a power of two).
std::uint32_t spread(const std::uint32_t key) noexcept {
    const auto folded = static_cast<std::int64_t>((key ^ 0xDEADBEEFU) & 0x7FFFFFFFU);
    auto value = 16807 * (folded % 127773) - 2836 * (folded / 127773);
    if (value < 0) value += 0x7FFFFFFF;
    return static_cast<std::uint32_t>(value);
}

// The entries form one chain in walk order. The entries of one bucket are adjacent in the chain, in ascending key
// order, and each bucket remembers its first and last entry.
class WalkTable final {
public:
    void add(const std::uint32_t key, const std::size_t source) {
        auto place = place_of(key);
        if (!place) return; // the key is already present: its entry keeps its place
        if (entries_.size() + 1 > buckets_.size()) {
            regroup(buckets_.size() < eightfold_below ? buckets_.size() * 8 : buckets_.size() * 2);
            place = place_of(key);
        }
        const auto entry = entries_.size();
        entries_.push_back({key, source, none, none});
        const auto after = *place == none ? tail_ : entries_[*place].previous;
        link_before(entry, *place);
        auto& [first, last] = buckets_[bucket_of(key)];
        if (first == none) first = last = entry;
        else if (first == *place) first = entry;
        else if (last == after) last = entry;
    }

    [[nodiscard]] std::vector<std::size_t> walk() const {
        std::vector<std::size_t> order;
        order.reserve(entries_.size());
        for (auto at = head_; at != none; at = entries_[at].next) order.push_back(entries_[at].source);
        return order;
    }

private:
    static constexpr std::size_t none = std::numeric_limits<std::size_t>::max();
    struct Entry final {
        std::uint32_t key{};
        std::size_t source{};
        std::size_t previous{}, next{};
    };

    [[nodiscard]] std::size_t bucket_of(const std::uint32_t key) const noexcept { return spread(key) & (buckets_.size() - 1); }

    // The entry a new key goes before (`none` appends it to the chain), or nullopt when the key is present. A key whose
    // bucket is empty goes to the end of the chain; otherwise it joins its bucket's run at its ascending place.
    [[nodiscard]] std::optional<std::size_t> place_of(const std::uint32_t key) const {
        const auto& [first, last] = buckets_[bucket_of(key)];
        if (first == none) return none;
        for (auto at = last;; at = entries_[at].previous) {
            if (entries_[at].key == key) return std::nullopt;
            if (entries_[at].key < key) return entries_[at].next;
            if (at == first) return at;
        }
    }

    void link_before(const std::size_t entry, const std::size_t before) {
        auto& self = entries_[entry];
        self.next = before;
        self.previous = before == none ? tail_ : entries_[before].previous;
        if (self.previous == none) head_ = entry;
        else entries_[self.previous].next = entry;
        if (before == none) tail_ = entry;
        else entries_[before].previous = entry;
    }

    void unlink(const std::size_t entry) {
        const auto& self = entries_[entry];
        if (self.previous == none) head_ = self.next;
        else entries_[self.previous].next = self.next;
        if (self.next == none) tail_ = self.previous;
        else entries_[self.next].previous = self.previous;
    }

    void move_before(const std::size_t entry, const std::size_t before) {
        unlink(entry);
        link_before(entry, before);
    }

    // WST-99: growing regroups the chain. Visiting the entries in chain order, the first entry of each new bucket stays
    // where it is and every later entry of that bucket moves to its ascending place in the bucket's run.
    void regroup(const std::size_t count) {
        buckets_.assign(count, {none, none});
        for (auto entry = head_; entry != none;) {
            const auto following = entries_[entry].next;
            const auto key = entries_[entry].key;
            auto& [first, last] = buckets_[bucket_of(key)];
            if (first == none) {
                first = last = entry;
            } else if (!(key < entries_[last].key)) {
                if (entries_[last].next != entry) move_before(entry, entries_[last].next);
                last = entry;
            } else {
                for (auto before = last;; before = entries_[before].previous) {
                    if (before == first) {
                        move_before(entry, before);
                        first = entry;
                        break;
                    }
                    if (!(key < entries_[entries_[before].previous].key)) {
                        move_before(entry, before);
                        break;
                    }
                }
            }
            entry = following;
        }
    }

    std::vector<Entry> entries_;
    std::vector<std::pair<std::size_t, std::size_t>> buckets_ =
        std::vector<std::pair<std::size_t, std::size_t>>(initial_buckets, {none, none});
    std::size_t head_{none}, tail_{none};
};

} // namespace

std::uint32_t name_key(const std::string_view text) noexcept {
    std::uint32_t crc = 0xFFFFFFFFU;
    for (const unsigned char byte : text) crc = (crc >> 8U) ^ crc_lookup[(crc ^ byte) & 0xFFU];
    return ~crc;
}

std::vector<std::size_t> table_walk_order(const std::span<const std::uint32_t> keys) {
    WalkTable table;
    for (std::size_t i = 0; i < keys.size(); ++i) table.add(keys[i], i);
    return table.walk();
}

} // namespace eawr::sim::galactic::story
