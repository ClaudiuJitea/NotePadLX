#include "XBracketsCommon.h"

#include <filesystem>
#include <fstream>
#include <iterator>

namespace XBrackets
{
    // NPLX: with std::filesystem and fstream (upstream: Win32 files)
    bool isExistingFile(const TCHAR* filePath) noexcept
    {
        std::error_code ec;
        return std::filesystem::is_regular_file(std::filesystem::u8path(nplxToUtf8(filePath)), ec);
    }

    bool isExistingFile(const tstr& filePath) noexcept
    {
        return isExistingFile(filePath.c_str());
    }

    std::vector<char> readFile(const TCHAR* filePath, bool isBinary /* = false */)
    {
        std::ifstream in(std::filesystem::u8path(nplxToUtf8(filePath)), std::ios::binary);
        if ( !in )
            return {};
        std::vector<char> buf((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        if ( !isBinary )
            buf.push_back(0); // the trailing '\0'
        return buf;
    }

    bool writeFile(const TCHAR* filePath, const std::vector<char>& data, bool isBinary /* = false */)
    {
        std::ofstream out(std::filesystem::u8path(nplxToUtf8(filePath)), std::ios::binary | std::ios::trunc);
        if ( !out )
            return false;
        size_t toWrite = data.size();
        if ( !isBinary && toWrite > 0 && data.back() == 0 )
            --toWrite; // exclude the trailing '\0'
        out.write(data.data(), static_cast<std::streamsize>(toWrite));
        return static_cast<bool>(out);
    }

    // NPLX: the configuration's strings are UTF-8 (upstream: the ANSI code page)
    tstr string_to_tstr(const std::string& str)
    {
        return nplxFromUtf8(str);
    }

    tstr string_to_tstr_changecase(const std::string& str, eStringCase strCase)
    {
        tstr result = nplxFromUtf8(str);
        for ( auto& c : result )
            c = (strCase == scUpper) ? _totupper(c) : _totlower(c);
        return result;
    }
}
