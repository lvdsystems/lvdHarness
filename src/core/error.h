// SPDX-License-Identifier: Apache-2.0
#pragma once
// Cross-module error type (std::expected<T, Error> across module boundaries).

#include <expected>
#include <string>
#include <utility>

namespace lvd::core {

enum class ErrorCode {
    Ok = 0,
    Io,
    InvalidFormat,   // hostile / corrupt input
    Unsupported,
    SchemaVersion,
    NotFound,
    Internal,
    Cancelled,       // operation stopped through a CancelToken (INF-08)
};

struct Error {
    ErrorCode code = ErrorCode::Internal;
    std::string message;  // English only (I18N-04); never contains document content
};

template <typename T>
using Result = std::expected<T, Error>;

inline std::unexpected<Error> fail(ErrorCode code, std::string message) {
    return std::unexpected<Error>(Error{code, std::move(message)});
}

}  // namespace lvd::core