#ifndef PAK_ERROR_HPP
#define PAK_ERROR_HPP

#include <stdexcept>
#include <string>

namespace pak {

// Base exception for all PAK / EwAF256 / zlib codec errors.
class PakError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

} // namespace pak

#endif // PAK_ERROR_HPP
