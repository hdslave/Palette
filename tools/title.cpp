// Bake the fixed logotype with Core Text. No font is loaded by the instrument.
#include <CoreGraphics/CoreGraphics.h>
#include <CoreText/CoreText.h>
#include <cstdio>
int main()
{
    unsigned char mask[56 * 348] = {};
    auto space = CGColorSpaceCreateDeviceGray();
    auto ctx = CGBitmapContextCreate(mask, 348, 56, 8, 348, space, kCGImageAlphaNone);
    auto font = CTFontCreateWithName(CFSTR("Baskerville-SemiBoldItalic"), 64, nullptr);
    auto attrs = CFDictionaryCreateMutable(nullptr, 0, nullptr, nullptr);
    CFDictionarySetValue(attrs, kCTFontAttributeName, font);
    CFDictionarySetValue(attrs, kCTForegroundColorFromContextAttributeName, kCFBooleanTrue);
    auto s = CFAttributedStringCreate(nullptr, CFSTR("Palette"), attrs);
    auto line = CTLineCreateWithAttributedString(s);
    auto rect = CTLineGetImageBounds(line, ctx);
    CGContextSetGrayFillColor(ctx, 1, 1);
    CGContextSetTextPosition(ctx, (348 - rect.size.width) / 2 - rect.origin.x,
                             (56 - rect.size.height) / 2 - rect.origin.y);
    CTLineDraw(line, ctx);
    fwrite(mask, 1, sizeof(mask), stdout);
}
