// SPDX-License-Identifier: GPL-3.0-or-later
// Relay NX — a small JSON reader/writer: the source catalogs and the app's
// own configuration are JSON, and pulling in a parser is more than this needs.

#pragma once

#include <string>
#include <utility>
#include <vector>

namespace relay::json
{

class Value
{
  public:
    using Array  = std::vector<Value>;
    using Object = std::vector<std::pair<std::string, Value>>;

    enum class Type
    {
        Null,
        Bool,
        Number,
        String,
        Array,
        Object,
    };

    Value() = default;
    Value(bool value) : type(Type::Bool), boolean(value) {}
    Value(double value) : type(Type::Number), number(value) {}
    Value(int value) : type(Type::Number), number(value) {}
    Value(long long value) : type(Type::Number), number(static_cast<double>(value)) {}
    Value(unsigned long long value) : type(Type::Number), number(static_cast<double>(value)) {}
    Value(const char* value) : type(Type::String), text(value) {}
    Value(std::string value) : type(Type::String), text(std::move(value)) {}

    static Value makeArray()
    {
        Value v;
        v.type = Type::Array;
        return v;
    }
    static Value makeObject()
    {
        Value v;
        v.type = Type::Object;
        return v;
    }

    Type getType() const { return this->type; }
    bool isNull() const { return this->type == Type::Null; }
    bool isBool() const { return this->type == Type::Bool; }
    bool isNumber() const { return this->type == Type::Number; }
    bool isString() const { return this->type == Type::String; }
    bool isArray() const { return this->type == Type::Array; }
    bool isObject() const { return this->type == Type::Object; }

    bool asBool(bool fallback = false) const { return this->type == Type::Bool ? this->boolean : fallback; }
    double asNumber(double fallback = 0) const { return this->type == Type::Number ? this->number : fallback; }
    long long asInt(long long fallback = 0) const
    {
        return this->type == Type::Number ? static_cast<long long>(this->number) : fallback;
    }
    std::string asString(const std::string& fallback = "") const
    {
        return this->type == Type::String ? this->text : fallback;
    }

    const Array& asArray() const { return this->array; }
    const Object& asObject() const { return this->object; }
    Array& getArray() { return this->array; }
    Object& getObject() { return this->object; }

    /// The value of `key` in an object, nullptr when there is none.
    const Value* find(const std::string& key) const;
    /// A member, made when it is missing.
    Value& operator[](const std::string& key);
    void set(const std::string& key, Value value);
    void push(Value value);

    size_t size() const;

    std::string dump() const;

  private:
    Type type = Type::Null;
    bool boolean = false;
    double number = 0;
    std::string text;
    Array array;
    Object object;

    void dumpTo(std::string& out) const;
};

/// Reads `text`. False, and `error` filled, when it is not JSON.
bool parse(const std::string& text, Value& out, std::string* error = nullptr);

} // namespace relay::json
