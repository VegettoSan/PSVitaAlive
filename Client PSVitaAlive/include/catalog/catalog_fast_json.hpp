#pragma once

#include "yyjson.h"

#include <cstddef>
#include <cstdint>

namespace psvitaalive::catalog_parse {

// Non-owning views. A parsed doc and its in-situ input outlive all of them.
class FastJsonArray;
class FastJsonValue {
public:
    explicit FastJsonValue(yyjson_val* value = nullptr) : value_(value) {}
    explicit operator bool() const { return value_ != nullptr && !yyjson_is_null(value_); }
    FastJsonValue operator[](const char* key) const { return FastJsonValue(yyjson_obj_get(value_, key)); }
    const char* string() const {
        const char* s = yyjson_get_str(value_);
        return s ? s : "";
    }
    std::uint64_t getUInteger() const { return yyjson_get_uint(value_); }
    bool getBoolean() const { return yyjson_get_bool(value_); }
    bool isBool() const { return yyjson_is_bool(value_); }
    FastJsonArray getArray() const;
private:
    yyjson_val* value_;
};

class FastJsonArray {
public:
    explicit FastJsonArray(yyjson_val* value) : value_(value) {}
    std::size_t size() const { return yyjson_arr_size(value_); }
    class Iterator {
    public:
        explicit Iterator(yyjson_val* array = nullptr) {
            if (array && yyjson_arr_iter_init(array, &iter_)) ++(*this);
        }
        bool operator!=(const Iterator& other) const { return current_ != other.current_; }
        void operator++() { current_ = yyjson_arr_iter_next(&iter_); }
        FastJsonValue operator*() const { return FastJsonValue(current_); }
    private:
        yyjson_arr_iter iter_{};
        yyjson_val* current_ = nullptr;
    };
    Iterator begin() const { return Iterator(value_); }
    Iterator end() const { return Iterator(); }
private:
    yyjson_val* value_;
};

inline FastJsonArray FastJsonValue::getArray() const { return FastJsonArray(value_); }

inline FastJsonValue fastField(const FastJsonValue& object, const char* key, const char* compactKey) {
    const auto legacy = object[key];
    return legacy || !compactKey ? legacy : object[compactKey];
}

} // namespace psvitaalive::catalog_parse
