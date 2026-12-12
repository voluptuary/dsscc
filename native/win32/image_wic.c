#include "internal.h"

#include <windows.h>
#include <wincodec.h>

#include <stdlib.h>
#include <string.h>

static int wic_decode_rgba(const uint8_t *data, size_t len, DssccPixels *out) {
    HRESULT hr = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    int initialized = (hr == S_OK || hr == S_FALSE);
    if (hr != S_OK && hr != S_FALSE && hr != RPC_E_CHANGED_MODE) {
        /* COM already initialized with another apartment model: proceed. */
    }
    IWICImagingFactory *factory = NULL;
    IWICStream *stream = NULL;
    IWICBitmapDecoder *decoder = NULL;
    IWICBitmapFrameDecode *frame = NULL;
    IWICFormatConverter *converter = NULL;
    uint8_t *pixels = NULL;
    int success = 0;

    hr = CoCreateInstance(&CLSID_WICImagingFactory, NULL, CLSCTX_INPROC_SERVER,
                          &IID_IWICImagingFactory, (void **)&factory);
    if (FAILED(hr)) goto done;
    hr = factory->lpVtbl->CreateStream(factory, &stream);
    if (FAILED(hr)) goto done;
    hr = stream->lpVtbl->InitializeFromMemory(stream, (BYTE *)data, (UINT)len);
    if (FAILED(hr)) goto done;
    hr = factory->lpVtbl->CreateDecoderFromStream(factory, (IStream *)stream, NULL,
                                                  WICDecodeMetadataCacheOnDemand, &decoder);
    if (FAILED(hr)) goto done;
    hr = decoder->lpVtbl->GetFrame(decoder, 0, &frame);
    if (FAILED(hr)) goto done;
    hr = factory->lpVtbl->CreateFormatConverter(factory, &converter);
    if (FAILED(hr)) goto done;
    hr = converter->lpVtbl->Initialize(converter, (IWICBitmapSource *)frame,
                                       &GUID_WICPixelFormat32bppRGBA,
                                       WICBitmapDitherTypeNone, NULL, 0.0,
                                       WICBitmapPaletteTypeCustom);
    if (FAILED(hr)) goto done;
    UINT width = 0, height = 0;
    hr = converter->lpVtbl->GetSize(converter, &width, &height);
    if (FAILED(hr) || width == 0 || height == 0 ||
        (uint64_t)width * height > 16000000ull) {
        goto done;
    }
    pixels = malloc((size_t)width * height * 4);
    if (!pixels) goto done;
    hr = converter->lpVtbl->CopyPixels(converter, NULL, width * 4,
                                       (size_t)width * height * 4, pixels);
    if (FAILED(hr)) goto done;
    out->width = width;
    out->height = height;
    out->rgba = pixels;
    out->has_alpha = 0;
    {
        size_t total = (size_t)width * height;
        for (size_t i = 0; i < total; i++) {
            if (pixels[i * 4 + 3] < 255) { out->has_alpha = 1; break; }
        }
    }
    pixels = NULL;
    success = 1;
done:
    free(pixels);
    if (converter) converter->lpVtbl->Release(converter);
    if (frame) frame->lpVtbl->Release(frame);
    if (decoder) decoder->lpVtbl->Release(decoder);
    if (stream) stream->lpVtbl->Release(stream);
    if (factory) factory->lpVtbl->Release(factory);
    if (initialized) CoUninitialize();
    return success ? 0 : -1;
}

int dsscc_wic_validate_image(void *ctx, const uint8_t *data, size_t len) {
    (void)ctx;
    DssccPixels pixels;
    memset(&pixels, 0, sizeof(pixels));
    if (wic_decode_rgba(data, len, &pixels) != 0) return 0;
    dsscc_pixels_free(&pixels);
    return 1;
}

int dsscc_wic_decode(const uint8_t *data, size_t len, DssccPixels *out) {
    memset(out, 0, sizeof(*out));
    return wic_decode_rgba(data, len, out);
}
