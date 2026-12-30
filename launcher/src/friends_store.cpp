#include "friends_store.h"

#include <toml++/toml.hpp>

#include <cstdint>
#include <fstream>
#include <system_error>

namespace friends {

std::vector<Friend> LoadFriends(const std::filesystem::path& file) {
  std::vector<Friend> out;
  toml::table root;
  try {
    root = toml::parse_file(file.string());
  } catch (const std::exception&) {
    return out;
  }
  const toml::array* rows = root["friend"].as_array();
  if (!rows) return out;
  for (const toml::node& node : *rows) {
    const toml::table* row = node.as_table();
    if (!row) continue;
    Friend f;
    f.name = (*row)["name"].value_or(std::string{});
    f.address = (*row)["address"].value_or(std::string{});
    f.port = static_cast<std::uint16_t>((*row)["port"].value_or<std::int64_t>(kDefaultPort));
    if (!f.address.empty()) out.push_back(std::move(f));
  }
  return out;
}

bool SaveFriends(const std::filesystem::path& file, const std::vector<Friend>& list, std::string& error) {
  toml::array rows;
  for (const Friend& f : list) {
    toml::table row;
    row.insert("name", f.name);
    row.insert("address", f.address);
    row.insert("port", static_cast<std::int64_t>(f.port));
    rows.push_back(std::move(row));
  }
  toml::table root;
  root.insert("friend", std::move(rows));

  std::error_code ec;
  std::filesystem::create_directories(file.parent_path(), ec);
  const std::filesystem::path temp = file.string() + ".tmp";
  {
    std::ofstream out(temp, std::ios::trunc);
    if (!out) {
      error = "could not write " + temp.string();
      return false;
    }
    out << root;
  }
  std::filesystem::rename(temp, file, ec);
  if (ec) {
    error = "could not save " + file.string() + ": " + ec.message();
    return false;
  }
  return true;
}

}  // namespace friends
