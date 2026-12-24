// The combat calculator's types as the tests write them: a monster's identity is
// its name, and a set of names is a set.
#pragma once
#include <osrs_dps/scaling.hpp>

namespace reflected {

template <> struct Foreign<std::shared_ptr<const osrs_dps::Identity>> : std::true_type {
  static nb::object to_py(const std::shared_ptr<const osrs_dps::Identity>& held) { return nb::str(held->name.c_str()); }
  static std::shared_ptr<const osrs_dps::Identity> from_py(nb::handle name) {
    if (!PyUnicode_Check(name.ptr())) throw Mismatch("a monster's identity is its name");
    return std::make_shared<const osrs_dps::Identity>(nb::cast<std::string>(name));
  }
};
template <> struct Foreign<osrs_dps::NameSet> : std::true_type {
  static nb::object to_py(const osrs_dps::NameSet& names) {
    nb::set out;
    for (const auto& each : names) out.add(nb::str(each.text.c_str()));
    return nb::steal(PyFrozenSet_New(out.ptr()));
  }
  static osrs_dps::NameSet from_py(nb::handle names) {
    osrs_dps::NameSet out;
    for (nb::handle each : names) out.insert(nb::cast<std::string>(each));
    return out;
  }
};
// Written as names and read back as the bits they set.
template <> struct Foreign<osrs_dps::Attributes> : std::true_type {
  static nb::object to_py(const osrs_dps::Attributes& held) { return nb::int_(held.bits); }
  static osrs_dps::Attributes from_py(nb::handle held) {
    osrs_dps::Attributes out;
    if (PyLong_Check(held.ptr())) out.bits = nb::cast<std::uint32_t>(held);
    else for (nb::handle each : held) out.insert(nb::cast<std::string>(each));
    return out;
  }
};

}  // namespace reflected
