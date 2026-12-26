#pragma once

#include "uuid.hpp"

#include <compare>
#include <expected>
#include <utility>

namespace sovereign
{

template<typename Tag>
class Identifier final
{
public:
    Identifier() = default;

    explicit Identifier(Uuid value) noexcept
        :
        value_(std::move(value))
    {
    }

    [[nodiscard]]
    static std::expected<Identifier, UuidError> Generate(
        common::SecureRandomBytesProvider provider = nullptr) noexcept
    {
        auto uuid = Uuid::Generate(provider);
        if (!uuid)
        {
            return std::unexpected(uuid.error());
        }
        return Identifier(std::move(*uuid));
    }

    [[nodiscard]]
    static Identifier Nil() noexcept
    {
        return Identifier(Uuid::Nil());
    }

    [[nodiscard]]
    bool IsNil() const noexcept
    {
        return value_.IsNil();
    }

    [[nodiscard]]
    const Uuid& Value() const noexcept
    {
        return value_;
    }

    [[nodiscard]]
    std::string ToString() const
    {
        return value_.ToString();
    }

    auto operator<=>(const Identifier&) const = default;

private:
    Uuid value_;
};

} // namespace sovereign
