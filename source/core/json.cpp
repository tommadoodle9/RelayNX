// SPDX-License-Identifier: GPL-3.0-or-later
// Relay NX — the JSON reader/writer of core/json.hpp

#include "core/json.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace relay::json
{

const Value* Value::find(const std::string& key) const
{
    if (this->type != Type::Object)
        return nullptr;
    for (const auto& entry : this->object)
        if (entry.first == key)
            return &entry.second;
    return nullptr;
}

Value& Value::operator[](const std::string& key)
{
    if (this->type != Type::Object)
    {
        this->type = Type::Object;
        this->object.clear();
    }
    for (auto& entry : this->object)
        if (entry.first == key)
            return entry.second;
    this->object.emplace_back(key, Value());
    return this->object.back().second;
}

void Value::set(const std::string& key, Value value)
{
    (*this)[key] = std::move(value);
}

void Value::push(Value value)
{
    if (this->type != Type::Array)
    {
        this->type = Type::Array;
        this->array.clear();
    }
    this->array.push_back(std::move(value));
}

size_t Value::size() const
{
    if (this->type == Type::Array)
        return this->array.size();
    if (this->type == Type::Object)
        return this->object.size();
    return 0;
}

namespace
{

void writeString(std::string& out, const std::string& text)
{
    out += '"';
    for (unsigned char c : text)
    {
        switch (c)
        {
            case '"':
                out += "\\\"";
                break;
            case '\\':
                out += "\\\\";
                break;
            case '\n':
                out += "\\n";
                break;
            case '\r':
                out += "\\r";
                break;
            case '\t':
                out += "\\t";
                break;
            default:
                if (c < 0x20)
                {
                    char buffer[8];
                    std::snprintf(buffer, sizeof(buffer), "\\u%04x", c);
                    out += buffer;
                }
                else
                    out += static_cast<char>(c);
        }
    }
    out += '"';
}

} // namespace

void Value::dumpTo(std::string& out) const
{
    switch (this->type)
    {
        case Type::Null:
            out += "null";
            break;
        case Type::Bool:
            out += this->boolean ? "true" : "false";
            break;
        case Type::Number:
        {
            char buffer[40];
            if (std::fabs(this->number - std::floor(this->number)) < 1e-9 && std::fabs(this->number) < 1e15)
                std::snprintf(buffer, sizeof(buffer), "%lld", static_cast<long long>(this->number));
            else
                std::snprintf(buffer, sizeof(buffer), "%.6f", this->number);
            out += buffer;
            break;
        }
        case Type::String:
            writeString(out, this->text);
            break;
        case Type::Array:
        {
            out += '[';
            bool first = true;
            for (const Value& item : this->array)
            {
                if (!first)
                    out += ',';
                first = false;
                item.dumpTo(out);
            }
            out += ']';
            break;
        }
        case Type::Object:
        {
            out += '{';
            bool first = true;
            for (const auto& entry : this->object)
            {
                if (!first)
                    out += ',';
                first = false;
                writeString(out, entry.first);
                out += ':';
                entry.second.dumpTo(out);
            }
            out += '}';
            break;
        }
    }
}

std::string Value::dump() const
{
    std::string out;
    this->dumpTo(out);
    return out;
}

namespace
{

struct Parser
{
    const std::string& text;
    size_t pos = 0;
    std::string error;

    explicit Parser(const std::string& text) : text(text) {}

    void skipSpace()
    {
        while (this->pos < this->text.size())
        {
            char c = this->text[this->pos];
            if (c == ' ' || c == '\t' || c == '\n' || c == '\r')
                this->pos++;
            else
                break;
        }
    }

    bool fail(const std::string& why)
    {
        if (this->error.empty())
            this->error = why + " at offset " + std::to_string(this->pos);
        return false;
    }

    bool parseValue(Value& out);

    bool parseString(std::string& out)
    {
        if (this->pos >= this->text.size() || this->text[this->pos] != '"')
            return this->fail("expected a string");
        this->pos++;
        while (this->pos < this->text.size())
        {
            char c = this->text[this->pos++];
            if (c == '"')
                return true;
            if (c != '\\')
            {
                out += c;
                continue;
            }
            if (this->pos >= this->text.size())
                return this->fail("unterminated escape");
            char escape = this->text[this->pos++];
            switch (escape)
            {
                case '"':
                case '\\':
                case '/':
                    out += escape;
                    break;
                case 'b':
                    out += '\b';
                    break;
                case 'f':
                    out += '\f';
                    break;
                case 'n':
                    out += '\n';
                    break;
                case 'r':
                    out += '\r';
                    break;
                case 't':
                    out += '\t';
                    break;
                case 'u':
                {
                    if (this->pos + 4 > this->text.size())
                        return this->fail("short \\u escape");
                    unsigned code = 0;
                    for (int i = 0; i < 4; i++)
                    {
                        char digit = this->text[this->pos++];
                        code <<= 4;
                        if (digit >= '0' && digit <= '9')
                            code |= digit - '0';
                        else if (digit >= 'a' && digit <= 'f')
                            code |= digit - 'a' + 10;
                        else if (digit >= 'A' && digit <= 'F')
                            code |= digit - 'A' + 10;
                        else
                            return this->fail("bad \\u escape");
                    }
                    // UTF-8
                    if (code < 0x80)
                        out += static_cast<char>(code);
                    else if (code < 0x800)
                    {
                        out += static_cast<char>(0xC0 | (code >> 6));
                        out += static_cast<char>(0x80 | (code & 0x3F));
                    }
                    else
                    {
                        out += static_cast<char>(0xE0 | (code >> 12));
                        out += static_cast<char>(0x80 | ((code >> 6) & 0x3F));
                        out += static_cast<char>(0x80 | (code & 0x3F));
                    }
                    break;
                }
                default:
                    return this->fail("unknown escape");
            }
        }
        return this->fail("unterminated string");
    }

    bool parseNumber(Value& out)
    {
        size_t start = this->pos;
        while (this->pos < this->text.size())
        {
            char c = this->text[this->pos];
            if ((c >= '0' && c <= '9') || c == '-' || c == '+' || c == '.' || c == 'e' || c == 'E')
                this->pos++;
            else
                break;
        }
        if (start == this->pos)
            return this->fail("expected a number");
        out = Value(std::strtod(this->text.substr(start, this->pos - start).c_str(), nullptr));
        return true;
    }
};

bool Parser::parseValue(Value& out)
{
    this->skipSpace();
    if (this->pos >= this->text.size())
        return this->fail("unexpected end of input");

    char c = this->text[this->pos];
    if (c == '{')
    {
        this->pos++;
        out = Value::makeObject();
        this->skipSpace();
        if (this->pos < this->text.size() && this->text[this->pos] == '}')
        {
            this->pos++;
            return true;
        }
        while (true)
        {
            this->skipSpace();
            std::string key;
            if (!this->parseString(key))
                return false;
            this->skipSpace();
            if (this->pos >= this->text.size() || this->text[this->pos] != ':')
                return this->fail("expected ':'");
            this->pos++;
            Value member;
            if (!this->parseValue(member))
                return false;
            out.set(key, std::move(member));
            this->skipSpace();
            if (this->pos >= this->text.size())
                return this->fail("unterminated object");
            if (this->text[this->pos] == ',')
            {
                this->pos++;
                continue;
            }
            if (this->text[this->pos] == '}')
            {
                this->pos++;
                return true;
            }
            return this->fail("expected ',' or '}'");
        }
    }
    if (c == '[')
    {
        this->pos++;
        out = Value::makeArray();
        this->skipSpace();
        if (this->pos < this->text.size() && this->text[this->pos] == ']')
        {
            this->pos++;
            return true;
        }
        while (true)
        {
            Value item;
            if (!this->parseValue(item))
                return false;
            out.push(std::move(item));
            this->skipSpace();
            if (this->pos >= this->text.size())
                return this->fail("unterminated array");
            if (this->text[this->pos] == ',')
            {
                this->pos++;
                continue;
            }
            if (this->text[this->pos] == ']')
            {
                this->pos++;
                return true;
            }
            return this->fail("expected ',' or ']'");
        }
    }
    if (c == '"')
    {
        std::string text;
        if (!this->parseString(text))
            return false;
        out = Value(std::move(text));
        return true;
    }
    if (this->text.compare(this->pos, 4, "true") == 0)
    {
        this->pos += 4;
        out = Value(true);
        return true;
    }
    if (this->text.compare(this->pos, 5, "false") == 0)
    {
        this->pos += 5;
        out = Value(false);
        return true;
    }
    if (this->text.compare(this->pos, 4, "null") == 0)
    {
        this->pos += 4;
        out = Value();
        return true;
    }
    return this->parseNumber(out);
}

} // namespace

bool parse(const std::string& text, Value& out, std::string* error)
{
    Parser parser(text);
    if (!parser.parseValue(out))
    {
        if (error)
            *error = parser.error;
        return false;
    }
    return true;
}

} // namespace relay::json
