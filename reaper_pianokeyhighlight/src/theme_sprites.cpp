#include "theme_sprites.h"

#include <objbase.h>
#include <shlwapi.h>
#include <wincodec.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstring>
#include <fstream>

namespace rpk
{

namespace
{

// ============================================================================
// Minimal, self-contained RFC 1951 Inflate (for PKZIP Deflate method 8)
// ============================================================================
struct BitReader
{
    const uint8_t* data = nullptr;
    size_t size = 0;
    size_t pos = 0;
    uint32_t bitBuf = 0;
    int bitCnt = 0;

    bool EnsureBits(int n)
    {
        while (bitCnt < n)
        {
            if (pos >= size) return false;
            bitBuf |= static_cast<uint32_t>(data[pos++]) << bitCnt;
            bitCnt += 8;
        }
        return true;
    }

    uint32_t ReadBits(int n, bool& ok)
    {
        if (n == 0) return 0;
        if (!EnsureBits(n)) { ok = false; return 0; }
        const uint32_t v = bitBuf & ((1u << n) - 1u);
        bitBuf >>= n;
        bitCnt -= n;
        return v;
    }

    void AlignToByte()
    {
        const int drop = bitCnt & 7;
        bitBuf >>= drop;
        bitCnt -= drop;
    }
};

struct HuffTable
{
    static constexpr int MAX_BITS = 15;
    std::array<int, MAX_BITS + 1> count{};
    std::array<int, MAX_BITS + 1> firstCode{};
    std::array<int, MAX_BITS + 1> firstSym{};
    std::vector<uint16_t> symbols;

    bool Build(const uint8_t* lengths, int numSyms)
    {
        count.fill(0);
        for (int i = 0; i < numSyms; ++i)
        {
            if (lengths[i] > MAX_BITS) return false;
            if (lengths[i] > 0) ++count[lengths[i]];
        }

        int code = 0;
        int idx = 0;
        for (int bits = 1; bits <= MAX_BITS; ++bits)
        {
            code = (code + count[bits - 1]) << 1;
            firstCode[bits] = code;
            firstSym[bits] = idx;
            idx += count[bits];
        }

        symbols.assign(static_cast<size_t>(idx), 0);
        std::array<int, MAX_BITS + 1> nextOffs = firstSym;
        for (int i = 0; i < numSyms; ++i)
        {
            const int len = lengths[i];
            if (len > 0)
            {
                symbols[static_cast<size_t>(nextOffs[len]++)] = static_cast<uint16_t>(i);
            }
        }
        return true;
    }

    int Decode(BitReader& br, bool& ok) const
    {
        int code = 0;
        for (int bits = 1; bits <= MAX_BITS; ++bits)
        {
            const uint32_t b = br.ReadBits(1, ok);
            if (!ok) return -1;
            code = (code << 1) | static_cast<int>(b);
            const int diff = code - firstCode[bits];
            if (diff >= 0 && diff < count[bits])
            {
                return symbols[static_cast<size_t>(firstSym[bits] + diff)];
            }
        }
        ok = false;
        return -1;
    }
};

bool InflateRawDeflate(const uint8_t* src, size_t srcLen, std::vector<uint8_t>& dst, size_t expectedOutLen)
{
    dst.clear();
    if (expectedOutLen > 0 && expectedOutLen <= 16u * 1024u * 1024u)
    {
        dst.reserve(expectedOutLen);
    }

    static constexpr int LEN_BASE[29] = {
        3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,
        35,43,51,59,67,83,99,115,131,163,195,227,258
    };
    static constexpr int LEN_EXTRA[29] = {
        0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,
        3,3,3,3,4,4,4,4,5,5,5,5,0
    };
    static constexpr int DIST_BASE[30] = {
        1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,
        257,385,513,769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577
    };
    static constexpr int DIST_EXTRA[30] = {
        0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,
        7,7,8,8,9,9,10,10,11,11,12,12,13,13
    };
    static constexpr int CL_ORDER[19] = {
        16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15
    };

    BitReader br{ src, srcLen, 0, 0, 0 };
    bool ok = true;

    for (;;)
    {
        const uint32_t bfinal = br.ReadBits(1, ok);
        const uint32_t btype = br.ReadBits(2, ok);
        if (!ok) return false;

        if (btype == 0)
        {
            br.AlignToByte();
            const uint32_t len = br.ReadBits(16, ok);
            const uint32_t nlen = br.ReadBits(16, ok);
            if (!ok || ((len ^ 0xFFFFu) != nlen)) return false;
            if (br.pos + len > br.size) return false;
            dst.insert(dst.end(), br.data + br.pos, br.data + br.pos + len);
            br.pos += len;
        }
        else if (btype == 1 || btype == 2)
        {
            HuffTable litLenTbl;
            HuffTable distTbl;

            if (btype == 1)
            {
                std::array<uint8_t, 288> ll{};
                for (int i = 0; i <= 143; ++i) ll[i] = 8;
                for (int i = 144; i <= 255; ++i) ll[i] = 9;
                for (int i = 256; i <= 279; ++i) ll[i] = 7;
                for (int i = 280; i <= 287; ++i) ll[i] = 8;
                std::array<uint8_t, 32> dl{};
                dl.fill(5);
                if (!litLenTbl.Build(ll.data(), 288) || !distTbl.Build(dl.data(), 32)) return false;
            }
            else
            {
                const int hlit = static_cast<int>(br.ReadBits(5, ok)) + 257;
                const int hdist = static_cast<int>(br.ReadBits(5, ok)) + 1;
                const int hclen = static_cast<int>(br.ReadBits(4, ok)) + 4;
                if (!ok || hlit > 286 || hdist > 30) return false;

                std::array<uint8_t, 19> clLens{};
                for (int i = 0; i < hclen; ++i)
                {
                    clLens[CL_ORDER[i]] = static_cast<uint8_t>(br.ReadBits(3, ok));
                }
                if (!ok) return false;

                HuffTable clTbl;
                if (!clTbl.Build(clLens.data(), 19)) return false;

                std::vector<uint8_t> allLens(static_cast<size_t>(hlit + hdist), 0);
                int i = 0;
                while (i < hlit + hdist)
                {
                    const int sym = clTbl.Decode(br, ok);
                    if (!ok || sym < 0) return false;
                    if (sym < 16)
                    {
                        allLens[static_cast<size_t>(i++)] = static_cast<uint8_t>(sym);
                    }
                    else if (sym == 16)
                    {
                        if (i == 0) return false;
                        const int rep = static_cast<int>(br.ReadBits(2, ok)) + 3;
                        const uint8_t prev = allLens[static_cast<size_t>(i - 1)];
                        for (int r = 0; r < rep && i < hlit + hdist; ++r) allLens[static_cast<size_t>(i++)] = prev;
                    }
                    else if (sym == 17)
                    {
                        const int rep = static_cast<int>(br.ReadBits(3, ok)) + 3;
                        for (int r = 0; r < rep && i < hlit + hdist; ++r) allLens[static_cast<size_t>(i++)] = 0;
                    }
                    else if (sym == 18)
                    {
                        const int rep = static_cast<int>(br.ReadBits(7, ok)) + 11;
                        for (int r = 0; r < rep && i < hlit + hdist; ++r) allLens[static_cast<size_t>(i++)] = 0;
                    }
                    else
                    {
                        return false;
                    }
                }
                if (!ok) return false;
                if (!litLenTbl.Build(allLens.data(), hlit) || !distTbl.Build(allLens.data() + hlit, hdist)) return false;
            }

            for (;;)
            {
                const int sym = litLenTbl.Decode(br, ok);
                if (!ok || sym < 0) return false;
                if (sym < 256)
                {
                    dst.push_back(static_cast<uint8_t>(sym));
                }
                else if (sym == 256)
                {
                    break;
                }
                else
                {
                    const int lIdx = sym - 257;
                    if (lIdx < 0 || lIdx >= 29) return false;
                    const int length = LEN_BASE[lIdx] + static_cast<int>(br.ReadBits(LEN_EXTRA[lIdx], ok));
                    const int dSym = distTbl.Decode(br, ok);
                    if (!ok || dSym < 0 || dSym >= 30) return false;
                    const int dist = DIST_BASE[dSym] + static_cast<int>(br.ReadBits(DIST_EXTRA[dSym], ok));
                    if (!ok || dist <= 0 || static_cast<size_t>(dist) > dst.size()) return false;
                    if (dst.size() + static_cast<size_t>(length) > 16u * 1024u * 1024u) return false;
                    for (int k = 0; k < length; ++k)
                    {
                        dst.push_back(dst[dst.size() - static_cast<size_t>(dist)]);
                    }
                }
            }
        }
        else
        {
            return false;
        }

        if (bfinal) break;
    }

    return true;
}

uint16_t ReadU16(const uint8_t* p) { return static_cast<uint16_t>(p[0] | (static_cast<uint16_t>(p[1]) << 8)); }
uint32_t ReadU32(const uint8_t* p)
{
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

std::wstring NarrowToWideWithFallback(const std::string& s)
{
    if (s.empty()) return {};
    // Try strict UTF-8 first
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.c_str(), static_cast<int>(s.size()), nullptr, 0);
    if (n > 0)
    {
        std::wstring w(static_cast<size_t>(n), L'\0');
        MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.c_str(), static_cast<int>(s.size()), w.data(), n);
        if (GetFileAttributesW(w.c_str()) != INVALID_FILE_ATTRIBUTES)
        {
            return w;
        }
        // Keep UTF-8 result as default, but also check ACP in case file came from ANSI INI
        int na = MultiByteToWideChar(CP_ACP, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0);
        if (na > 0)
        {
            std::wstring wa(static_cast<size_t>(na), L'\0');
            MultiByteToWideChar(CP_ACP, 0, s.c_str(), static_cast<int>(s.size()), wa.data(), na);
            if (GetFileAttributesW(wa.c_str()) != INVALID_FILE_ATTRIBUTES)
            {
                return wa;
            }
        }
        return w;
    }

    // Fallback to Windows ANSI code page (e.g. en-dash 0x96 in .ReaperTheme INI files)
    n = MultiByteToWideChar(CP_ACP, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) return {};
    std::wstring wa(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_ACP, 0, s.c_str(), static_cast<int>(s.size()), wa.data(), n);
    return wa;
}

std::wstring Utf8ToWide(const std::string& s)
{
    return NarrowToWideWithFallback(s);
}

std::string ToLowerAscii(std::string s)
{
    for (char& c : s)
    {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        if (c == '\\') c = '/';
    }
    return s;
}

bool EndsWithNoCase(const std::string& s, const char* suffix)
{
    const std::string sl = ToLowerAscii(s);
    const std::string suf = ToLowerAscii(suffix);
    return sl.size() >= suf.size() && sl.compare(sl.size() - suf.size(), suf.size(), suf) == 0;
}

bool ReadFileBytes(const std::wstring& path, std::vector<uint8_t>& out)
{
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f.is_open()) return false;
    const std::streamoff sz = f.tellg();
    if (sz <= 0 || sz > 64 * 1024 * 1024) return false;
    f.seekg(0, std::ios::beg);
    out.resize(static_cast<size_t>(sz));
    return static_cast<bool>(f.read(reinterpret_cast<char*>(out.data()), sz));
}

// Scores a ZIP entry path for a desired filename (e.g., "piano_white_key_sel.png") and DPI tier.
// Higher score wins; -1 = no match.
int ScoreThemeEntryPath(const std::string& entryPath, const std::string& targetNameLower, int dpiTier)
{
    const std::string low = ToLowerAscii(entryPath);
    const size_t slash = low.rfind('/');
    const std::string base = (slash == std::string::npos) ? low : low.substr(slash + 1);
    if (base != targetNameLower) return -1;

    const bool has200 = (low.find("/200/") != std::string::npos);
    const bool has150 = (low.find("/150/") != std::string::npos);
    const bool isAlt = (low.find("/alt/") != std::string::npos);
    int score = 100;
    if (isAlt) score -= 50;

    if (dpiTier >= 200)
    {
        if (has200) score += 30;
        else if (has150) score += 15;
    }
    else if (dpiTier >= 150)
    {
        if (has150) score += 30;
        else if (!has200) score += 15;
    }
    else
    {
        if (!has150 && !has200) score += 30;
        else if (has150) score += 10;
    }
    return score;
}

struct ZipExtractedFiles
{
    std::vector<uint8_t> whiteNorm;
    std::vector<uint8_t> whiteSel;
    std::vector<uint8_t> blackSel;
};

bool ExtractPianoPngsFromZip(const std::wstring& zipPath, int dpiTier, ZipExtractedFiles& out)
{
    std::vector<uint8_t> zip;
    if (!ReadFileBytes(zipPath, zip) || zip.size() < 22) return false;

    // Locate End of Central Directory (EOCD)
    const size_t maxBack = std::min<size_t>(zip.size(), 65557);
    size_t eocdPos = std::string::npos;
    for (size_t i = zip.size() - 22; ; --i)
    {
        if (ReadU32(&zip[i]) == 0x06054B50u)
        {
            eocdPos = i;
            break;
        }
        if (i == 0 || (zip.size() - i) >= maxBack) break;
    }
    if (eocdPos == std::string::npos) return false;

    const uint16_t totalEntries = ReadU16(&zip[eocdPos + 10]);
    const uint32_t cdSize = ReadU32(&zip[eocdPos + 12]);
    const uint32_t cdOffset = ReadU32(&zip[eocdPos + 16]);
    if (static_cast<size_t>(cdOffset) + cdSize > zip.size()) return false;

    struct BestMatch
    {
        int score = -1;
        uint16_t method = 0;
        uint32_t compSize = 0;
        uint32_t uncompSize = 0;
        uint32_t localOffset = 0;
    };
    BestMatch bestWhiteNorm, bestWhiteSel, bestBlackSel;

    size_t p = cdOffset;
    for (uint16_t e = 0; e < totalEntries && p + 46 <= zip.size(); ++e)
    {
        if (ReadU32(&zip[p]) != 0x02014B50u) break;
        const uint16_t method = ReadU16(&zip[p + 10]);
        const uint32_t compSize = ReadU32(&zip[p + 20]);
        const uint32_t uncompSize = ReadU32(&zip[p + 24]);
        const uint16_t nameLen = ReadU16(&zip[p + 28]);
        const uint16_t extraLen = ReadU16(&zip[p + 30]);
        const uint16_t commentLen = ReadU16(&zip[p + 32]);
        const uint32_t localOffset = ReadU32(&zip[p + 42]);

        if (p + 46 + nameLen + extraLen + commentLen > zip.size()) break;
        std::string name(reinterpret_cast<const char*>(&zip[p + 46]), nameLen);
        p += 46 + nameLen + extraLen + commentLen;

        auto consider = [&](BestMatch& bm, const char* target)
        {
            const int sc = ScoreThemeEntryPath(name, target, dpiTier);
            if (sc > bm.score)
            {
                bm = { sc, method, compSize, uncompSize, localOffset };
            }
        };
        consider(bestWhiteNorm, "piano_white_key.png");
        consider(bestWhiteSel, "piano_white_key_sel.png");
        consider(bestBlackSel, "piano_black_key_sel.png");
    }

    auto extractEntry = [&](const BestMatch& bm, std::vector<uint8_t>& dst) -> bool
    {
        if (bm.score < 0) return false;
        if (static_cast<size_t>(bm.localOffset) + 30 > zip.size()) return false;
        if (ReadU32(&zip[bm.localOffset]) != 0x04034B50u) return false;
        const uint16_t lNameLen = ReadU16(&zip[bm.localOffset + 26]);
        const uint16_t lExtraLen = ReadU16(&zip[bm.localOffset + 28]);
        const size_t dataOffs = static_cast<size_t>(bm.localOffset) + 30 + lNameLen + lExtraLen;
        if (dataOffs + bm.compSize > zip.size()) return false;

        if (bm.method == 0)
        {
            dst.assign(zip.begin() + static_cast<std::ptrdiff_t>(dataOffs),
                       zip.begin() + static_cast<std::ptrdiff_t>(dataOffs + bm.compSize));
            return true;
        }
        if (bm.method == 8)
        {
            return InflateRawDeflate(&zip[dataOffs], bm.compSize, dst, bm.uncompSize);
        }
        return false;
    };

    bool any = false;
    any |= extractEntry(bestWhiteNorm, out.whiteNorm);
    any |= extractEntry(bestWhiteSel, out.whiteSel);
    any |= extractEntry(bestBlackSel, out.blackSel);
    return any;
}

std::string ReadIniKeyValue(const std::wstring& filePath, const char* keyPrefix)
{
    std::vector<uint8_t> txtBytes;
    if (!ReadFileBytes(filePath, txtBytes)) return {};

    std::string txt(reinterpret_cast<const char*>(txtBytes.data()), txtBytes.size());
    const size_t prefixLen = std::strlen(keyPrefix);
    size_t pos = 0;
    while (pos < txt.size())
    {
        size_t eol = txt.find_first_of("\r\n", pos);
        if (eol == std::string::npos) eol = txt.size();
        const std::string line = txt.substr(pos, eol - pos);
        pos = (eol < txt.size()) ? (eol + 1) : txt.size();
        if (line.size() > prefixLen && _strnicmp(line.c_str(), keyPrefix, prefixLen) == 0)
        {
            std::string val = line.substr(prefixLen);
            while (!val.empty() && (val.back() == ' ' || val.back() == '\t')) val.pop_back();
            return val;
        }
    }
    return {};
}

bool LoadPianoPngsFromUiImgTarget(const std::string& baseDir, const std::string& uiImg, int dpiTier,
                                  ZipExtractedFiles& out, std::string& outResolvedSource)
{
    if (uiImg.empty()) return false;

    const bool isAbsolute = (uiImg.size() >= 2 && uiImg[1] == ':') ||
                            (uiImg.size() >= 2 && uiImg[0] == '\\' && uiImg[1] == '\\');
    const std::string candidate = (isAbsolute || baseDir.empty()) ? uiImg : (baseDir + "\\" + uiImg);

    // Case 1: ui_img points directly to a .ReaperThemeZip / .zip archive (very common in REAPER!)
    if (EndsWithNoCase(candidate, ".reaperthemezip") || EndsWithNoCase(candidate, ".zip"))
    {
        if (ExtractPianoPngsFromZip(Utf8ToWide(candidate), dpiTier, out))
        {
            outResolvedSource = candidate;
            return true;
        }
        return false;
    }

    // Case 2: ui_img points to an unpacked image directory
    auto tryLoad = [&](const char* fname, std::vector<uint8_t>& dst) -> bool
    {
        if (dpiTier >= 200 && ReadFileBytes(Utf8ToWide(candidate + "\\200\\" + fname), dst)) return true;
        if (dpiTier >= 150 && ReadFileBytes(Utf8ToWide(candidate + "\\150\\" + fname), dst)) return true;
        return ReadFileBytes(Utf8ToWide(candidate + "\\" + fname), dst);
    };
    bool any = false;
    any |= tryLoad("piano_white_key.png", out.whiteNorm);
    any |= tryLoad("piano_white_key_sel.png", out.whiteSel);
    any |= tryLoad("piano_black_key_sel.png", out.blackSel);
    if (any)
    {
        outResolvedSource = candidate;
        return true;
    }

    // Case 3: ui_img might be a zip stem without extension
    if (ExtractPianoPngsFromZip(Utf8ToWide(candidate + ".ReaperThemeZip"), dpiTier, out))
    {
        outResolvedSource = candidate + ".ReaperThemeZip";
        return true;
    }
    return false;
}

bool LoadPianoPngsFromUnpackedTheme(const std::string& themePathUtf8, const std::string& colorThemesDir,
                                    int dpiTier, ZipExtractedFiles& out, std::string& outResolvedSource)
{
    const std::wstring wThemePath = Utf8ToWide(themePathUtf8);
    const std::string uiImg = ReadIniKeyValue(wThemePath, "ui_img=");

    const size_t slash = themePathUtf8.find_last_of("\\/");
    const std::string themeDir = (slash == std::string::npos) ? std::string() : themePathUtf8.substr(0, slash);

    if (!uiImg.empty())
    {
        if (LoadPianoPngsFromUiImgTarget(themeDir, uiImg, dpiTier, out, outResolvedSource)) return true;
        if (!colorThemesDir.empty() && colorThemesDir != themeDir &&
            LoadPianoPngsFromUiImgTarget(colorThemesDir, uiImg, dpiTier, out, outResolvedSource))
        {
            return true;
        }
    }

    // Fallback: check sibling .ReaperThemeZip with same stem
    const std::string siblingZip = themePathUtf8 + "Zip";
    if (ExtractPianoPngsFromZip(Utf8ToWide(siblingZip), dpiTier, out))
    {
        outResolvedSource = siblingZip;
        return true;
    }
    return false;
}

bool DecodePngToNineSlice(const std::vector<uint8_t>& pngBytes, bool trimTransparentRows, NineSliceSprite& out)
{
    out = {};
    if (pngBytes.empty()) return false;

    const HRESULT coHr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const bool didInitCom = SUCCEEDED(coHr);

    IWICImagingFactory* factory = nullptr;
    IStream* memStream = nullptr;
    IWICBitmapDecoder* decoder = nullptr;
    IWICBitmapFrameDecode* frame = nullptr;
    IWICFormatConverter* converter = nullptr;
    bool ok = false;

    do
    {
        if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                    IID_PPV_ARGS(&factory))) || !factory)
        {
            break;
        }

        memStream = SHCreateMemStream(pngBytes.data(), static_cast<UINT>(pngBytes.size()));
        if (!memStream) break;

        if (FAILED(factory->CreateDecoderFromStream(memStream, nullptr, WICDecodeMetadataCacheOnDemand, &decoder)) || !decoder)
        {
            break;
        }
        if (FAILED(decoder->GetFrame(0, &frame)) || !frame) break;
        if (FAILED(factory->CreateFormatConverter(&converter)) || !converter) break;
        if (FAILED(converter->Initialize(frame, GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone,
                                         nullptr, 0.0, WICBitmapPaletteTypeCustom)))
        {
            break;
        }

        UINT w = 0, h = 0;
        if (FAILED(converter->GetSize(&w, &h)) || w == 0 || h == 0 || w > 2048 || h > 2048) break;

        std::vector<PixelBGRA> raw(static_cast<size_t>(w) * static_cast<size_t>(h));
        if (FAILED(converter->CopyPixels(nullptr, w * 4, static_cast<UINT>(raw.size() * 4),
                                         reinterpret_cast<BYTE*>(raw.data()))))
        {
            break;
        }

        auto isPink = [](const PixelBGRA& p) -> bool
        {
            return p.r == 255 && p.g == 0 && p.b == 255 && p.a == 255;
        };

        const int iw = static_cast<int>(w);
        const int ih = static_cast<int>(h);

        // Parse standard REAPER pink-line borders (1px outer border stripped when present)
        const bool hasPink = (iw >= 3 && ih >= 3) && (isPink(raw[0]) || isPink(raw[static_cast<size_t>(iw * ih - 1)]));

        int srcX0 = 0, srcY0 = 0, srcW = iw, srcH = ih;
        int leftFixed = 0, topFixed = 0, rightFixed = 0, bottomFixed = 0;

        if (hasPink)
        {
            int tlX = 0;
            while (tlX < iw && isPink(raw[static_cast<size_t>(tlX)])) ++tlX;
            int tlY = 0;
            while (tlY < ih && isPink(raw[static_cast<size_t>(tlY) * static_cast<size_t>(iw)])) ++tlY;

            int brX = 0;
            while (brX < iw && isPink(raw[static_cast<size_t>(ih - 1) * static_cast<size_t>(iw) + static_cast<size_t>(iw - 1 - brX)])) ++brX;
            int brY = 0;
            while (brY < ih && isPink(raw[static_cast<size_t>(ih - 1 - brY) * static_cast<size_t>(iw) + static_cast<size_t>(iw - 1)])) ++brY;

            srcX0 = 1;
            srcY0 = 1;
            srcW = iw - 2;
            srcH = ih - 2;
            leftFixed = std::clamp(tlX - 1, 0, srcW);
            topFixed = std::clamp(tlY - 1, 0, srcH);
            rightFixed = std::clamp(brX - 1, 0, srcW - leftFixed);
            bottomFixed = std::clamp(brY - 1, 0, srcH - topFixed);
        }

        // Optionally trim completely transparent top/bottom padding rows (e.g. piano_black_key_sel.png's 1px transparent top/bottom)
        if (trimTransparentRows && srcH > 2)
        {
            auto rowIsAllTransparent = [&](int y) -> bool
            {
                const size_t rowOffs = static_cast<size_t>(srcY0 + y) * static_cast<size_t>(iw) + static_cast<size_t>(srcX0);
                for (int x = 0; x < srcW; ++x)
                {
                    if (raw[rowOffs + static_cast<size_t>(x)].a > 8) return false;
                }
                return true;
            };

            while (srcH > 2 && rowIsAllTransparent(0))
            {
                ++srcY0;
                --srcH;
                if (topFixed > 0) --topFixed;
            }
            while (srcH > 2 && rowIsAllTransparent(srcH - 1))
            {
                --srcH;
                if (bottomFixed > 0) --bottomFixed;
            }
        }

        out.width = srcW;
        out.height = srcH;
        out.leftFixed = leftFixed;
        out.topFixed = topFixed;
        out.rightFixed = rightFixed;
        out.bottomFixed = bottomFixed;
        out.pixels.resize(static_cast<size_t>(srcW) * static_cast<size_t>(srcH));

        for (int y = 0; y < srcH; ++y)
        {
            const PixelBGRA* srcRow = &raw[static_cast<size_t>(srcY0 + y) * static_cast<size_t>(iw) + static_cast<size_t>(srcX0)];
            PixelBGRA* dstRow = &out.pixels[static_cast<size_t>(y) * static_cast<size_t>(srcW)];
            std::memcpy(dstRow, srcRow, static_cast<size_t>(srcW) * sizeof(PixelBGRA));
        }

        ok = true;
    } while (false);

    if (converter) converter->Release();
    if (frame) frame->Release();
    if (decoder) decoder->Release();
    if (memStream) memStream->Release();
    if (factory) factory->Release();
    if (didInitCom) CoUninitialize();

    return ok;
}

void RgbToHsl(uint8_t r8, uint8_t g8, uint8_t b8, double& h, double& s, double& l)
{
    const double r = static_cast<double>(r8) / 255.0;
    const double g = static_cast<double>(g8) / 255.0;
    const double b = static_cast<double>(b8) / 255.0;

    const double maxC = std::max({ r, g, b });
    const double minC = std::min({ r, g, b });
    const double d = maxC - minC;

    l = 0.5 * (maxC + minC);
    if (d < 1e-6)
    {
        h = 0.0;
        s = 0.0;
        return;
    }

    s = (l > 0.5) ? (d / (2.0 - maxC - minC)) : (d / (maxC + minC));
    if (maxC == r) h = (g - b) / d + (g < b ? 6.0 : 0.0);
    else if (maxC == g) h = (b - r) / d + 2.0;
    else h = (r - g) / d + 4.0;
    h /= 6.0;
}

void HslToRgb(double h, double s, double l, uint8_t& r8, uint8_t& g8, uint8_t& b8)
{
    auto hue2rgb = [](double p, double q, double t) -> double
    {
        if (t < 0.0) t += 1.0;
        if (t > 1.0) t -= 1.0;
        if (t < 1.0 / 6.0) return p + (q - p) * 6.0 * t;
        if (t < 1.0 / 2.0) return q;
        if (t < 2.0 / 3.0) return p + (q - p) * (2.0 / 3.0 - t) * 6.0;
        return p;
    };

    double r, g, b;
    if (s < 1e-6)
    {
        r = g = b = l;
    }
    else
    {
        const double q = (l < 0.5) ? (l * (1.0 + s)) : (l + s - l * s);
        const double p = 2.0 * l - q;
        r = hue2rgb(p, q, h + 1.0 / 3.0);
        g = hue2rgb(p, q, h);
        b = hue2rgb(p, q, h - 1.0 / 3.0);
    }

    r8 = static_cast<uint8_t>(std::clamp(static_cast<int>(std::round(r * 255.0)), 0, 255));
    g8 = static_cast<uint8_t>(std::clamp(static_cast<int>(std::round(g * 255.0)), 0, 255));
    b8 = static_cast<uint8_t>(std::clamp(static_cast<int>(std::round(b * 255.0)), 0, 255));
}

int Map9SliceCoord(int d, int dstLen, int srcLen, int fixedStart, int fixedEnd) noexcept
{
    if (srcLen <= 1 || dstLen <= 1) return 0;

    // If destination is smaller than the fixed margins combined, scale proportionally
    if (dstLen <= fixedStart + fixedEnd)
    {
        return std::clamp((d * (srcLen - 1)) / std::max(1, dstLen - 1), 0, srcLen - 1);
    }

    if (d < fixedStart)
    {
        return d;
    }
    if (d >= dstLen - fixedEnd)
    {
        return srcLen - (dstLen - d);
    }

    const int dstMid = dstLen - fixedStart - fixedEnd;
    const int srcMid = srcLen - fixedStart - fixedEnd;
    if (srcMid <= 0) return std::clamp(fixedStart, 0, srcLen - 1);

    const int rel = d - fixedStart;
    return fixedStart + std::clamp((rel * srcMid) / std::max(1, dstMid), 0, srcMid - 1);
}

} // namespace

PixelBGRA NineSliceSprite::Sample9Slice(int dx, int dy, int dstW, int dstH) const noexcept
{
    if (!Valid()) return {};
    const int sx = Map9SliceCoord(dx, dstW, width, leftFixed, rightFixed);
    const int sy = Map9SliceCoord(dy, dstH, height, topFixed, bottomFixed);
    return pixels[static_cast<size_t>(sy) * static_cast<size_t>(width) + static_cast<size_t>(sx)];
}

NineSliceSprite ThemeSprites::MakeHueShifted(const NineSliceSprite& src, COLORREF targetColor)
{
    NineSliceSprite out = src;
    if (!src.Valid()) return out;

    double th = 0.0, ts = 0.0, tl = 0.0;
    RgbToHsl(GetRValue(targetColor), GetGValue(targetColor), GetBValue(targetColor), th, ts, tl);

    for (auto& px : out.pixels)
    {
        if (px.a == 0) continue;
        double h = 0.0, s = 0.0, l = 0.0;
        RgbToHsl(px.r, px.g, px.b, h, s, l);

        // Preserve neutral gray pixels (e.g., 1px divider border in piano_white_key_sel.png)
        if (s < 0.08) continue;

        // Replace hue with target hue while preserving the theme sprite's 3D lightness & specular highlights
        const double newS = std::clamp(s * (0.40 + 0.60 * ts), 0.0, 1.0);
        HslToRgb(th, newS, l, px.r, px.g, px.b);
    }

    return out;
}

bool ThemeSprites::EnsureLoaded(const char* themeFilePathUtf8, const char* resourcePathUtf8, int dpi)
{
    const std::string themeKey = (themeFilePathUtf8 && themeFilePathUtf8[0]) ? std::string(themeFilePathUtf8) : std::string("*empty*");
    const std::string resPath = (resourcePathUtf8 && resourcePathUtf8[0]) ? std::string(resourcePathUtf8) : std::string();
    const int dpiTier = (dpi >= 168) ? 200 : ((dpi >= 120) ? 150 : 100);

    if (m_loadedThemePath == themeKey && m_loadedDpiTier == dpiTier)
    {
        return HasWhiteSprites() || HasBlackSprites();
    }

    Clear();
    m_loadedThemePath = themeKey;
    m_loadedDpiTier = dpiTier;

    const std::string colorThemesDir = resPath.empty() ? std::string() : (resPath + "\\ColorThemes");
    ZipExtractedFiles extracted;
    bool gotAny = false;

    const bool isExplicitFile = !themeKey.empty() && themeKey[0] != '*';
    if (isExplicitFile)
    {
        if (EndsWithNoCase(themeKey, ".reaperthemezip") || EndsWithNoCase(themeKey, ".zip"))
        {
            if (ExtractPianoPngsFromZip(Utf8ToWide(themeKey), dpiTier, extracted))
            {
                m_resolvedAssetSource = themeKey;
                gotAny = true;
            }
        }
        else
        {
            gotAny = LoadPianoPngsFromUnpackedTheme(themeKey, colorThemesDir, dpiTier, extracted, m_resolvedAssetSource);
        }
    }

    // Fallback for "*unsaved*" (modified in Theme Tweaker or by another extension) or unresolved theme path:
    // Read ui_img= directly from <ResourcePath>\reaper.ini!
    if (!gotAny && !resPath.empty())
    {
        const std::string iniPath = resPath + "\\reaper.ini";
        const std::string uiImg = ReadIniKeyValue(Utf8ToWide(iniPath), "ui_img=");
        if (!uiImg.empty())
        {
            gotAny = LoadPianoPngsFromUiImgTarget(colorThemesDir, uiImg, dpiTier, extracted, m_resolvedAssetSource);
        }
    }

    if (gotAny)
    {
        if (!extracted.whiteNorm.empty()) DecodePngToNineSlice(extracted.whiteNorm, false, m_whiteKeyNorm);
        if (!extracted.whiteSel.empty()) DecodePngToNineSlice(extracted.whiteSel, false, m_whiteKeySel);
        if (!extracted.blackSel.empty()) DecodePngToNineSlice(extracted.blackSel, true, m_blackKeySel);
    }

    return HasWhiteSprites() || HasBlackSprites();
}

void ThemeSprites::EnsureColorVariants(bool useNativePlayback, COLORREF playCol, COLORREF scrubCol,
                                       COLORREF selCol, COLORREF clickCol, COLORREF hoverCol)
{
    if (m_variantsReady &&
        m_cachedNativePlay == useNativePlayback &&
        m_cachedPlayCol == playCol &&
        m_cachedScrubCol == scrubCol &&
        m_cachedSelCol == selCol &&
        m_cachedClickCol == clickCol &&
        m_cachedHoverCol == hoverCol)
    {
        return;
    }

    m_cachedNativePlay = useNativePlayback;
    m_cachedPlayCol = playCol;
    m_cachedScrubCol = scrubCol;
    m_cachedSelCol = selCol;
    m_cachedClickCol = clickCol;
    m_cachedHoverCol = hoverCol;

    if (m_whiteKeySel.Valid())
    {
        m_whiteVariants[0] = useNativePlayback ? m_whiteKeySel : MakeHueShifted(m_whiteKeySel, playCol);
        m_whiteVariants[1] = MakeHueShifted(m_whiteKeySel, scrubCol);
        m_whiteVariants[2] = MakeHueShifted(m_whiteKeySel, selCol);
        m_whiteVariants[3] = MakeHueShifted(m_whiteKeySel, clickCol);
        m_whiteVariants[4] = MakeHueShifted(m_whiteKeySel, hoverCol);
    }
    if (m_blackKeySel.Valid())
    {
        m_blackVariants[0] = useNativePlayback ? m_blackKeySel : MakeHueShifted(m_blackKeySel, playCol);
        m_blackVariants[1] = MakeHueShifted(m_blackKeySel, scrubCol);
        m_blackVariants[2] = MakeHueShifted(m_blackKeySel, selCol);
        m_blackVariants[3] = MakeHueShifted(m_blackKeySel, clickCol);
        m_blackVariants[4] = MakeHueShifted(m_blackKeySel, hoverCol);
    }

    m_variantsReady = true;
}

void ThemeSprites::Clear()
{
    m_loadedThemePath.clear();
    m_resolvedAssetSource.clear();
    m_loadedDpiTier = 0;
    m_whiteKeyNorm = {};
    m_whiteKeySel = {};
    m_blackKeySel = {};
    for (int i = 0; i < 5; ++i)
    {
        m_whiteVariants[i] = {};
        m_blackVariants[i] = {};
    }
    m_variantsReady = false;
}

} // namespace rpk
