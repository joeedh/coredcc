/* Former names of a layout's defs (plan A5 §4.6, level 2): FieldLayout::formerly and
 * takerOf. A payload of fields applies them through planFields (field_map/types.cc), one
 * of named entries through takerOf (block_fields.cc's targets). */
#include "coredcc/lib/field_layout.h"

#include "coredcc/base/id.h"
#include "coredcc/base/text.h"

#include <algorithm>
#include <cstring>
#include <string>

namespace coredcc {

/* A large layout's names, sorted by hash: its defs' own, and its former names. */
struct FieldLayout::NameIndex {
  struct Entry {
    uint64_t hash;
    int def;   /* the def that takes the name */
    int alias; /* -1 for the def's own name, else its index in aliases_ */
  };
  litestl::util::Vector<Entry> entries;

  static uint64_t hashOf(std::string_view name)
  {
    return detail::fnv1a64(name);
  }
  void sort()
  {
    std::sort(entries.data(), entries.data() + entries.size(),
              [](const Entry &a, const Entry &b) { return a.hash < b.hash; });
  }
};

const char *FieldLayout::nameAt(int def, int alias) const
{
  return alias >= 0 ? aliases_[alias].formerly.c_str() : defs_[def].apiName().c_str();
}

int FieldLayout::makeIndex()
{
  auto index = std::make_shared<NameIndex>();
  index->entries.reserve_exact(size_t(defs_.size() + aliases_.size()));
  for (int i = 0; i < int(defs_.size()); i++) {
    index->entries.append({NameIndex::hashOf(defs_[i].apiName().c_str()), i, -1});
  }
  index->sort();
  /* Equal names have equal hashes, so they sit in one run. */
  const auto &e = index->entries;
  for (int i = 0; i < int(e.size()); i++) {
    for (int k = i + 1; k < int(e.size()) && e[k].hash == e[i].hash; k++) {
      if (strcmp(nameAt(e[i].def, -1), nameAt(e[k].def, -1)) == 0) {
        return std::max(e[i].def, e[k].def);
      }
    }
  }
  index_ = std::move(index);
  return -1;
}

int FieldLayout::indexed(std::string_view name) const
{
  const NameIndex::Entry *first = index_->entries.data();
  const NameIndex::Entry *last = first + index_->entries.size();
  const uint64_t h = NameIndex::hashOf(name);
  const NameIndex::Entry *at = std::lower_bound(
      first, last, h, [](const NameIndex::Entry &x, uint64_t v) { return x.hash < v; });
  for (; at != last && at->hash == h; ++at) {
    if (name == nameAt(at->def, at->alias)) {
      return at->def;
    }
  }
  return -1;
}

FieldLayout &FieldLayout::formerly(std::string_view field, std::string_view oldName)
{
  /* The names last: one may hold a NUL, which ends the message. */
  const std::string names =
      " ('" + std::string(field) + "', '" + std::string(oldName) + "')";
  const char *why = nullptr;
  if (indexOf(field) < 0) {
    why = "no def has that name";
  } else if (oldName.empty() || memchr(oldName.data(), 0, oldName.size())) {
    why = "a former name can't be empty or hold a NUL";
  } else if (indexOf(oldName) >= 0) {
    why = "a def has that name, and a field of a def's own name is that def's";
  } else {
    for (const Alias &a : aliases_) {
      if (oldName == a.formerly.c_str()) {
        why = "it is already a former name";
      }
    }
  }
  if (why) {
    if (status_.ok()) {
      status_ =
          Status::error(StatusCode::InvalidArgument,
                        (std::string("FieldLayout::formerly: ") + why + names).c_str());
    }
    return *this;
  }
  aliases_.append(Alias{lsString(field), lsString(oldName)});
  if (index_) {
    /* Copies share the index: this layout gets its own, with the former name. */
    auto index = std::make_shared<NameIndex>(*index_);
    index->entries.append(
        {NameIndex::hashOf(oldName), indexOf(field), int(aliases_.size()) - 1});
    index->sort();
    index_ = std::move(index);
  }
  return *this;
}

int FieldLayout::takerOf(std::string_view name) const
{
  if (index_) {
    return indexed(name); /* names and former names never coincide (formerly) */
  }
  const int at = indexOf(name);
  if (at >= 0) {
    return at;
  }
  for (const Alias &a : aliases_) {
    if (name == a.formerly.c_str()) {
      return indexOf(a.field.c_str());
    }
  }
  return -1;
}

} // namespace coredcc
