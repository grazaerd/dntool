#ifndef COMPRESS_HPP
#define COMPRESS_HPP

#include <array>
#include <cstdint>
#include <vector>

#include "file_input.hpp"
#include "libdeflate.h"

class compress {
public:
    compress(int compress_level);
    
    bool work(unsigned char** out, uint64_t* outsz,  file_in& path) ;
    
private:
    std::array<uint64_t, 256> buffer;
    libdeflate_compressor* compressor;
    std::vector<unsigned char*> compressedfile {};
    uint64_t zlib_bound;
    std::vector<unsigned char*> in_memory {};
};

#endif