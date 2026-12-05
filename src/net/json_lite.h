#pragma once

#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

// A small JSON reader/writer for the WLED HTTP API replies. Not meant for large documents.
namespace json {

struct Value;
using Object = std::map<std::string, Value, std::less<>>;
using Array = std::vector<Value>;

struct Value {
    std::variant<std::nullptr_t, bool, double, std::string, std::shared_ptr<Array>, std::shared_ptr<Object>> data;

    bool is_null() const { return std::holds_alternative<std::nullptr_t>(data); }
    bool is_object() const { return std::holds_alternative<std::shared_ptr<Object>>(data); }
    bool is_array() const { return std::holds_alternative<std::shared_ptr<Array>>(data); }

    // Member lookup; returns a null value when this is not an object or the key is missing.
    const Value& operator[](std::string_view key) const;
    const Value& operator[](size_t index) const;
    size_t size() const;

    std::optional<double> number() const;
    std::optional<bool> boolean() const;
    std::optional<std::string> string() const;

    int to_int(int fallback) const;
    bool to_bool(bool fallback) const;
    std::string to_string(std::string fallback = {}) const;
};

std::optional<Value> parse(std::string_view text);

std::string quote(std::string_view text); // JSON string literal

} // namespace json
