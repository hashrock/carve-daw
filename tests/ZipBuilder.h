#pragma once

#include <string>
#include <vector>

#include <juce_core/juce_core.h>

// Zips built byte by byte, so a test says exactly what is in the directory:
// names in any encoding, flagged as UTF-8 or not.
namespace carve::tests
{

constexpr juce::uint16 utf8Flag = 1u << 11;

inline juce::uint32 crc32 (const std::string& data)
{
    juce::uint32 crc = 0xffffffff;

    for (const auto byte : data)
    {
        crc ^= (juce::uint8) byte;

        for (int bit = 0; bit < 8; ++bit)
            crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1u)));
    }

    return ~crc;
}

// A zip of stored entries, each named by raw bytes, with or without the
// UTF-8 flag. A name ending in '/' is a folder.
struct ZipBuilder
{
    struct Item { std::string name, data; juce::uint16 flags = 0; bool deflated = false; };
    std::vector<Item> items;

    ZipBuilder& add (std::string name, std::string data = {}, juce::uint16 flags = 0)
    {
        items.push_back ({ std::move (name), std::move (data), flags });
        return *this;
    }

    // Deflated, as zip tools pack nearly everything: raw deflate, no zlib
    // header (negative window bits).
    ZipBuilder& addDeflated (std::string name, std::string data)
    {
        items.push_back ({ std::move (name), std::move (data), 0, true });
        return *this;
    }

    static std::string deflate (const std::string& data)
    {
        juce::MemoryOutputStream packed;

        {
            juce::GZIPCompressorOutputStream zipper (packed, 9, -15);
            zipper.write (data.data(), data.size());
        }

        return { static_cast<const char*> (packed.getData()), packed.getDataSize() };
    }

    juce::MemoryBlock build() const
    {
        juce::MemoryOutputStream out, directory;

        auto put16 = [] (juce::OutputStream& s, int v)  { s.writeShort ((short) v); };
        auto put32 = [] (juce::OutputStream& s, juce::uint32 v)  { s.writeInt ((int) v); };

        for (const auto& item : items)
        {
            const auto offset = (juce::uint32) out.getPosition();
            const auto crc = crc32 (item.data);
            const auto size = (juce::uint32) item.data.size();
            const auto stored = item.deflated ? deflate (item.data) : item.data;
            const auto storedSize = (juce::uint32) stored.size();
            const int method = item.deflated ? 8 : 0;

            put32 (out, 0x04034b50);
            put16 (out, 20); put16 (out, item.flags); put16 (out, method); put16 (out, 0); put16 (out, 0x21);
            put32 (out, crc); put32 (out, storedSize); put32 (out, size);
            put16 (out, (int) item.name.size()); put16 (out, 0);
            out.write (item.name.data(), item.name.size());
            out.write (stored.data(), stored.size());

            put32 (directory, 0x02014b50);
            put16 (directory, 20); put16 (directory, 20); put16 (directory, item.flags); put16 (directory, method);
            put16 (directory, 0); put16 (directory, 0x21);
            put32 (directory, crc); put32 (directory, storedSize); put32 (directory, size);
            put16 (directory, (int) item.name.size()); put16 (directory, 0); put16 (directory, 0);
            put16 (directory, 0); put16 (directory, 0);
            put32 (directory, item.name.back() == '/' ? 0x10u : 0u);
            put32 (directory, offset);
            directory.write (item.name.data(), item.name.size());
        }

        const auto directoryOffset = (juce::uint32) out.getPosition();
        out.write (directory.getData(), directory.getDataSize());

        put32 (out, 0x06054b50);
        put16 (out, 0); put16 (out, 0);
        put16 (out, (int) items.size()); put16 (out, (int) items.size());
        put32 (out, (juce::uint32) directory.getDataSize()); put32 (out, directoryOffset);
        put16 (out, 0);

        return out.getMemoryBlock();
    }
};

} // namespace carve::tests
