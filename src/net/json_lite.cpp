#include "net/json_lite.h"

#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdio>

namespace json {

namespace {

const Value kNull{};

class Parser {
public:
    explicit Parser(std::string_view text) : s_(text) {}

    std::optional<Value> document()
    {
        auto value = parse_value(0);
        skip_ws();
        if (!value || pos_ != s_.size())
            return std::nullopt;
        return value;
    }

private:
    void skip_ws()
    {
        while (pos_ < s_.size() && std::isspace(static_cast<unsigned char>(s_[pos_])))
            ++pos_;
    }

    bool consume(char c)
    {
        skip_ws();
        if (pos_ < s_.size() && s_[pos_] == c) {
            ++pos_;
            return true;
        }
        return false;
    }

    bool literal(std::string_view word)
    {
        if (s_.substr(pos_, word.size()) == word) {
            pos_ += word.size();
            return true;
        }
        return false;
    }

    std::optional<Value> parse_value(int depth)
    {
        if (depth > 64)
            return std::nullopt;
        skip_ws();
        if (pos_ >= s_.size())
            return std::nullopt;
        const char c = s_[pos_];
        if (c == '{')
            return parse_object(depth);
        if (c == '[')
            return parse_array(depth);
        if (c == '"') {
            auto str = parse_string();
            if (!str)
                return std::nullopt;
            return Value{std::move(*str)};
        }
        if (literal("true"))
            return Value{true};
        if (literal("false"))
            return Value{false};
        if (literal("null"))
            return Value{nullptr};
        return parse_number();
    }

    std::optional<Value> parse_number()
    {
        const size_t start = pos_;
        while (pos_ < s_.size() && (std::isdigit(static_cast<unsigned char>(s_[pos_])) || s_[pos_] == '-' ||
                                    s_[pos_] == '+' || s_[pos_] == '.' || s_[pos_] == 'e' || s_[pos_] == 'E'))
            ++pos_;
        double value = 0;
        const auto [ptr, ec] = std::from_chars(s_.data() + start, s_.data() + pos_, value);
        if (start == pos_ || ec != std::errc() || ptr != s_.data() + pos_)
            return std::nullopt;
        return Value{value};
    }

    static void append_utf8(std::string& out, unsigned cp)
    {
        if (cp < 0x80) {
            out += static_cast<char>(cp);
        } else if (cp < 0x800) {
            out += static_cast<char>(0xC0 | (cp >> 6));
            out += static_cast<char>(0x80 | (cp & 0x3F));
        } else if (cp < 0x10000) {
            out += static_cast<char>(0xE0 | (cp >> 12));
            out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (cp & 0x3F));
        } else {
            out += static_cast<char>(0xF0 | (cp >> 18));
            out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
            out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (cp & 0x3F));
        }
    }

    std::optional<unsigned> hex4()
    {
        if (pos_ + 4 > s_.size())
            return std::nullopt;
        unsigned value = 0;
        const auto [ptr, ec] = std::from_chars(s_.data() + pos_, s_.data() + pos_ + 4, value, 16);
        if (ec != std::errc() || ptr != s_.data() + pos_ + 4)
            return std::nullopt;
        pos_ += 4;
        return value;
    }

    std::optional<std::string> parse_string()
    {
        if (!consume('"'))
            return std::nullopt;
        std::string out;
        while (pos_ < s_.size()) {
            const char c = s_[pos_++];
            if (c == '"')
                return out;
            if (c != '\\') {
                out += c;
                continue;
            }
            if (pos_ >= s_.size())
                return std::nullopt;
            const char e = s_[pos_++];
            switch (e) {
            case '"': out += '"'; break;
            case '\\': out += '\\'; break;
            case '/': out += '/'; break;
            case 'b': out += '\b'; break;
            case 'f': out += '\f'; break;
            case 'n': out += '\n'; break;
            case 'r': out += '\r'; break;
            case 't': out += '\t'; break;
            case 'u': {
                auto cp = hex4();
                if (!cp)
                    return std::nullopt;
                if (*cp >= 0xD800 && *cp < 0xDC00 && literal("\\u")) {
                    auto low = hex4();
                    if (!low)
                        return std::nullopt;
                    *cp = 0x10000 + ((*cp - 0xD800) << 10) + (*low - 0xDC00);
                }
                append_utf8(out, *cp);
                break;
            }
            default:
                return std::nullopt;
            }
        }
        return std::nullopt;
    }

    std::optional<Value> parse_object(int depth)
    {
        consume('{');
        auto object = std::make_shared<Object>();
        if (consume('}'))
            return Value{object};
        do {
            skip_ws();
            auto key = parse_string();
            if (!key || !consume(':'))
                return std::nullopt;
            auto value = parse_value(depth + 1);
            if (!value)
                return std::nullopt;
            (*object)[std::move(*key)] = std::move(*value);
        } while (consume(','));
        if (!consume('}'))
            return std::nullopt;
        return Value{object};
    }

    std::optional<Value> parse_array(int depth)
    {
        consume('[');
        auto array = std::make_shared<Array>();
        if (consume(']'))
            return Value{array};
        do {
            auto value = parse_value(depth + 1);
            if (!value)
                return std::nullopt;
            array->push_back(std::move(*value));
        } while (consume(','));
        if (!consume(']'))
            return std::nullopt;
        return Value{array};
    }

    std::string_view s_;
    size_t pos_ = 0;
};

} // namespace

const Value& Value::operator[](std::string_view key) const
{
    if (const auto* object = std::get_if<std::shared_ptr<Object>>(&data)) {
        const auto it = (*object)->find(key);
        if (it != (*object)->end())
            return it->second;
    }
    return kNull;
}

const Value& Value::operator[](size_t index) const
{
    if (const auto* array = std::get_if<std::shared_ptr<Array>>(&data))
        if (index < (*array)->size())
            return (**array)[index];
    return kNull;
}

size_t Value::size() const
{
    if (const auto* array = std::get_if<std::shared_ptr<Array>>(&data))
        return (*array)->size();
    if (const auto* object = std::get_if<std::shared_ptr<Object>>(&data))
        return (*object)->size();
    return 0;
}

std::optional<double> Value::number() const
{
    if (const auto* v = std::get_if<double>(&data))
        return *v;
    return std::nullopt;
}

std::optional<bool> Value::boolean() const
{
    if (const auto* v = std::get_if<bool>(&data))
        return *v;
    return std::nullopt;
}

std::optional<std::string> Value::string() const
{
    if (const auto* v = std::get_if<std::string>(&data))
        return *v;
    return std::nullopt;
}

int Value::to_int(int fallback) const
{
    const auto v = number();
    return v && std::isfinite(*v) ? static_cast<int>(*v) : fallback;
}

bool Value::to_bool(bool fallback) const
{
    return boolean().value_or(fallback);
}

std::string Value::to_string(std::string fallback) const
{
    auto v = string();
    return v ? std::move(*v) : std::move(fallback);
}

std::optional<Value> parse(std::string_view text)
{
    return Parser(text).document();
}

std::string quote(std::string_view text)
{
    std::string out = "\"";
    for (const char c : text) {
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (static_cast<unsigned char>(c) < 0x20) {
                char buffer[8];
                std::snprintf(buffer, sizeof buffer, "\\u%04x", static_cast<unsigned>(c));
                out += buffer;
            } else {
                out += c;
            }
        }
    }
    return out + "\"";
}

} // namespace json
