/*
 * isac_probe - exercises ISpatialAudioClient the way a game would, for testing
 * Wine's implementation from outside (channel capture on the host side).
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * Usage:
 *   isac_probe info
 *   isac_probe static  <static mask hex> <object type hex> <ms>
 *   isac_probe dynamic <static mask hex> <x> <y> <z> <volume> <ms>
 *   isac_probe move    <x0> <y0> <z0> <x1> <y1> <z1> <ms>   (jumps half way)
 *   isac_probe eos     <frames of the final pass>
 *   isac_probe api
 *
 * Every mode plays a 1 kHz sine of amplitude 0.5 on the one object it uses.
 */

#define COBJMACROS
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#include "initguid.h"
#include "windef.h"
#include "winbase.h"
#include "objbase.h"
#include "mmdeviceapi.h"
#include "audioclient.h"
#include "spatialaudioclient.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define BED_7_1_4 (AudioObjectType_FrontLeft | AudioObjectType_FrontRight | AudioObjectType_FrontCenter | \
                   AudioObjectType_LowFrequency | AudioObjectType_SideLeft | AudioObjectType_SideRight | \
                   AudioObjectType_BackLeft | AudioObjectType_BackRight | AudioObjectType_TopFrontLeft | \
                   AudioObjectType_TopFrontRight | AudioObjectType_TopBackLeft | AudioObjectType_TopBackRight)

static ISpatialAudioClient *sac;
static HANDLE event;
static WAVEFORMATEX format;
static double phase;
static int failures;

#define CHECK(cond, ...) do { \
        if (cond) printf("PASS "); else { printf("FAIL "); ++failures; } \
        printf(__VA_ARGS__); printf("\n"); \
    } while (0)

static void fill_tone(BYTE *buffer, UINT32 bytes)
{
    float *out = (float *)buffer;
    UINT32 i, frames = bytes / sizeof(float);

    for (i = 0; i < frames; ++i)
    {
        out[i] = 0.5f * (float)sin(phase);
        phase += 2.0 * M_PI * 1000.0 / format.nSamplesPerSec;
        if (phase > 2.0 * M_PI) phase -= 2.0 * M_PI;
    }
}

static HRESULT open_stream(AudioObjectType static_mask, UINT32 max_dynamic, ISpatialAudioObjectRenderStream **stream)
{
    SpatialAudioObjectRenderStreamActivationParams params;
    PROPVARIANT prop;

    memset(&params, 0, sizeof(params));
    params.ObjectFormat = &format;
    params.StaticObjectTypeMask = static_mask;
    params.MinDynamicObjectCount = 0;
    params.MaxDynamicObjectCount = max_dynamic;
    params.Category = AudioCategory_GameEffects;
    params.EventHandle = event;

    PropVariantInit(&prop);
    prop.vt = VT_BLOB;
    prop.blob.cbSize = sizeof(params);
    prop.blob.pBlobData = (BYTE *)&params;

    return ISpatialAudioClient_ActivateSpatialAudioStream(sac, &prop, &IID_ISpatialAudioObjectRenderStream,
            (void **)stream);
}

static int do_info(void)
{
    static const struct { AudioObjectType type; const char *name; } types[] =
    {
        { AudioObjectType_FrontLeft, "FrontLeft" }, { AudioObjectType_FrontRight, "FrontRight" },
        { AudioObjectType_FrontCenter, "FrontCenter" }, { AudioObjectType_LowFrequency, "LowFrequency" },
        { AudioObjectType_SideLeft, "SideLeft" }, { AudioObjectType_SideRight, "SideRight" },
        { AudioObjectType_BackLeft, "BackLeft" }, { AudioObjectType_BackRight, "BackRight" },
        { AudioObjectType_TopFrontLeft, "TopFrontLeft" }, { AudioObjectType_TopFrontRight, "TopFrontRight" },
        { AudioObjectType_TopBackLeft, "TopBackLeft" }, { AudioObjectType_TopBackRight, "TopBackRight" },
        { AudioObjectType_BottomFrontLeft, "BottomFrontLeft" }, { AudioObjectType_BackCenter, "BackCenter" },
    };
    AudioObjectType mask = 0;
    UINT32 count = ~0u, i;
    float x, y, z;
    HRESULT hr;

    hr = ISpatialAudioClient_GetMaxDynamicObjectCount(sac, &count);
    printf("GetMaxDynamicObjectCount hr %#lx count %u\n", hr, count);
    hr = ISpatialAudioClient_GetNativeStaticObjectTypeMask(sac, &mask);
    printf("GetNativeStaticObjectTypeMask hr %#lx mask %#x\n", hr, mask);
    hr = ISpatialAudioClient_IsSpatialAudioStreamAvailable(sac, &IID_ISpatialAudioObjectRenderStream, NULL);
    printf("IsSpatialAudioStreamAvailable(ISpatialAudioObjectRenderStream) hr %#lx\n", hr);
    hr = ISpatialAudioClient_IsSpatialAudioStreamAvailable(sac, &IID_IAudioClient, NULL);
    printf("IsSpatialAudioStreamAvailable(IAudioClient) hr %#lx\n", hr);
    for (i = 0; i < ARRAYSIZE(types); ++i)
    {
        x = y = z = 0.0f;
        hr = ISpatialAudioClient_GetStaticObjectPosition(sac, types[i].type, &x, &y, &z);
        printf("GetStaticObjectPosition(%s) hr %#lx %.4f %.4f %.4f\n", types[i].name, hr, x, y, z);
    }
    return 0;
}

/* Plays the tone on one object. With jump >= 0 the position changes to
 * (x1, y1, z1) after that many milliseconds. */
static int play(AudioObjectType static_mask, AudioObjectType type, UINT32 max_dynamic, float x, float y, float z,
        float volume, BOOL set_volume, int ms, int jump_ms, float x1, float y1, float z1, int eos_frames)
{
    ISpatialAudioObjectRenderStream *stream;
    ISpatialAudioObject *object;
    UINT32 dyn, frames, bytes, played = 0, total;
    BOOL active = TRUE;
    BYTE *buffer;
    HRESULT hr;

    hr = open_stream(static_mask, max_dynamic, &stream);
    printf("ActivateSpatialAudioStream hr %#lx\n", hr);
    if (FAILED(hr)) return 1;

    hr = ISpatialAudioObjectRenderStream_ActivateSpatialAudioObject(stream, type, &object);
    printf("ActivateSpatialAudioObject(%#x) hr %#lx\n", type, hr);
    if (FAILED(hr)) return 1;

    hr = ISpatialAudioObjectRenderStream_Start(stream);
    if (FAILED(hr)) { printf("Start hr %#lx\n", hr); return 1; }

    total = (UINT32)((double)ms * format.nSamplesPerSec / 1000.0);
    while (played < total && active)
    {
        if (WaitForSingleObject(event, 500) != WAIT_OBJECT_0) { printf("event timeout\n"); return 1; }
        hr = ISpatialAudioObjectRenderStream_BeginUpdatingAudioObjects(stream, &dyn, &frames);
        if (FAILED(hr)) { printf("Begin hr %#lx\n", hr); return 1; }
        if (frames)
        {
            hr = ISpatialAudioObject_GetBuffer(object, &buffer, &bytes);
            if (FAILED(hr)) { printf("GetBuffer hr %#lx\n", hr); return 1; }
            fill_tone(buffer, bytes);
            if (type == AudioObjectType_Dynamic)
            {
                if (jump_ms >= 0 && played >= (UINT32)((double)jump_ms * format.nSamplesPerSec / 1000.0))
                    hr = ISpatialAudioObject_SetPosition(object, x1, y1, z1);
                else
                    hr = ISpatialAudioObject_SetPosition(object, x, y, z);
                if (FAILED(hr)) { printf("SetPosition hr %#lx\n", hr); return 1; }
            }
            if (set_volume)
            {
                hr = ISpatialAudioObject_SetVolume(object, volume);
                if (FAILED(hr)) { printf("SetVolume hr %#lx\n", hr); return 1; }
            }
            played += frames;
            if (eos_frames >= 0 && played >= total)
            {
                hr = ISpatialAudioObject_SetEndOfStream(object, eos_frames);
                printf("SetEndOfStream(%d) hr %#lx, pass of %u frames\n", eos_frames, hr, frames);
                active = FALSE;
            }
        }
        hr = ISpatialAudioObjectRenderStream_EndUpdatingAudioObjects(stream);
        if (FAILED(hr)) { printf("End hr %#lx\n", hr); return 1; }
    }

    /* let the last buffers drain, feeding silence like a game would */
    for (played = 0; played < format.nSamplesPerSec / 4;)
    {
        if (WaitForSingleObject(event, 500) != WAIT_OBJECT_0) break;
        if (FAILED(ISpatialAudioObjectRenderStream_BeginUpdatingAudioObjects(stream, &dyn, &frames))) break;
        if (active && frames && SUCCEEDED(ISpatialAudioObject_GetBuffer(object, &buffer, &bytes)))
            memset(buffer, 0, bytes);
        ISpatialAudioObjectRenderStream_EndUpdatingAudioObjects(stream);
        played += frames;
    }

    ISpatialAudioObjectRenderStream_Stop(stream);
    ISpatialAudioObject_Release(object);
    ISpatialAudioObjectRenderStream_Release(stream);
    printf("played ok\n");
    return 0;
}

static void pass(ISpatialAudioObjectRenderStream *stream, UINT32 *dyn, UINT32 *frames)
{
    HRESULT hr;

    WaitForSingleObject(event, 500);
    hr = ISpatialAudioObjectRenderStream_BeginUpdatingAudioObjects(stream, dyn, frames);
    if (FAILED(hr)) printf("Begin hr %#lx\n", hr);
}

static int do_api(void)
{
    ISpatialAudioObjectRenderStream *stream;
    ISpatialAudioObject *obj[5], *front;
    UINT32 max = 0, count = ~0u, dyn, frames, bytes, i;
    AudioObjectType type;
    BOOL active;
    BYTE *buffer;
    HRESULT hr;

    ISpatialAudioClient_GetMaxDynamicObjectCount(sac, &max);
    printf("max dynamic objects %u\n", max);
    if (!max)
    {
        hr = open_stream(BED_7_1_4, 0, &stream);
        CHECK(hr == S_OK, "off: static only stream hr %#lx", hr);
        hr = ISpatialAudioObjectRenderStream_ActivateSpatialAudioObject(stream, AudioObjectType_Dynamic, &obj[0]);
        CHECK(hr == SPTLAUDCLNT_E_NO_MORE_OBJECTS, "off: dynamic activation hr %#lx", hr);
        hr = ISpatialAudioObjectRenderStream_GetAvailableDynamicObjectCount(stream, &count);
        CHECK(hr == S_OK && count == 0, "off: available hr %#lx count %u", hr, count);
        hr = ISpatialAudioObjectRenderStream_ActivateSpatialAudioObject(stream, AudioObjectType_FrontLeft, &front);
        CHECK(hr == S_OK, "off: static activation hr %#lx", hr);
        hr = ISpatialAudioObject_SetVolume(front, 0.5f);
        CHECK(hr == E_NOTIMPL, "off: SetVolume hr %#lx", hr);
        hr = ISpatialAudioObject_SetPosition(front, 0.0f, 0.0f, -1.0f);
        CHECK(hr == E_NOTIMPL, "off: SetPosition hr %#lx", hr);
        ISpatialAudioObject_Release(front);
        ISpatialAudioObjectRenderStream_Release(stream);
        return failures != 0;
    }

    hr = open_stream(BED_7_1_4, max + 1, &stream);
    CHECK(hr == AUDCLNT_E_UNSUPPORTED_FORMAT, "more than max objects hr %#lx", hr);

    hr = open_stream(BED_7_1_4, 0, &stream);
    CHECK(hr == S_OK, "stream without dynamic objects hr %#lx", hr);
    hr = ISpatialAudioObjectRenderStream_ActivateSpatialAudioObject(stream, AudioObjectType_Dynamic, &obj[0]);
    CHECK(hr == SPTLAUDCLNT_E_NO_MORE_OBJECTS, "dynamic object on a stream without any hr %#lx", hr);
    ISpatialAudioObjectRenderStream_Release(stream);

    hr = open_stream(BED_7_1_4 | AudioObjectType_Dynamic, 3, &stream);
    CHECK(hr == S_OK, "stream with 3 dynamic objects hr %#lx", hr);
    if (FAILED(hr)) return 1;

    hr = ISpatialAudioObjectRenderStream_GetAvailableDynamicObjectCount(stream, &count);
    CHECK(hr == S_OK && count == 3, "available hr %#lx count %u", hr, count);

    for (i = 0; i < 3; ++i)
    {
        hr = ISpatialAudioObjectRenderStream_ActivateSpatialAudioObject(stream, AudioObjectType_Dynamic, &obj[i]);
        CHECK(hr == S_OK, "activate dynamic %u hr %#lx", i, hr);
    }
    hr = ISpatialAudioObjectRenderStream_ActivateSpatialAudioObject(stream, AudioObjectType_Dynamic, &obj[3]);
    CHECK(hr == SPTLAUDCLNT_E_NO_MORE_OBJECTS, "4th dynamic object hr %#lx", hr);
    hr = ISpatialAudioObjectRenderStream_GetAvailableDynamicObjectCount(stream, &count);
    CHECK(hr == S_OK && count == 0, "available hr %#lx count %u", hr, count);

    hr = ISpatialAudioObject_GetAudioObjectType(obj[0], &type);
    CHECK(hr == S_OK && type == AudioObjectType_Dynamic, "type hr %#lx %#x", hr, type);
    hr = ISpatialAudioObject_SetPosition(obj[0], 1.0f, 0.0f, 0.0f);
    CHECK(hr == SPTLAUDCLNT_E_OUT_OF_ORDER, "SetPosition outside of an update hr %#lx", hr);
    hr = ISpatialAudioObject_SetVolume(obj[0], 1.0f);
    CHECK(hr == SPTLAUDCLNT_E_OUT_OF_ORDER, "SetVolume outside of an update hr %#lx", hr);

    hr = ISpatialAudioObjectRenderStream_ActivateSpatialAudioObject(stream, AudioObjectType_FrontLeft, &front);
    CHECK(hr == S_OK, "activate static hr %#lx", hr);

    hr = ISpatialAudioObjectRenderStream_Start(stream);
    CHECK(hr == S_OK, "Start hr %#lx", hr);

    /* pass 1: all objects updated */
    pass(stream, &dyn, &frames);
    CHECK(dyn == 0, "pass 1 available %u", dyn);
    for (i = 0; i < 3; ++i)
    {
        hr = ISpatialAudioObject_GetBuffer(obj[i], &buffer, &bytes);
        CHECK(hr == S_OK && bytes == frames * sizeof(float), "GetBuffer %u hr %#lx bytes %u", i, hr, bytes);
    }
    hr = ISpatialAudioObject_SetPosition(obj[0], 1.0f, 2.0f, -3.0f);
    CHECK(hr == S_OK, "SetPosition hr %#lx", hr);
    hr = ISpatialAudioObject_SetVolume(obj[0], 0.25f);
    CHECK(hr == S_OK, "SetVolume hr %#lx", hr);
    hr = ISpatialAudioObject_SetPosition(obj[0], NAN, 0.0f, 0.0f);
    CHECK(hr == E_INVALIDARG, "SetPosition(NaN) hr %#lx", hr);
    ISpatialAudioObject_GetBuffer(front, &buffer, &bytes);
    hr = ISpatialAudioObject_SetPosition(front, 1.0f, 0.0f, 0.0f);
    CHECK(hr == SPTLAUDCLNT_E_PROPERTY_NOT_SUPPORTED, "SetPosition on a static object hr %#lx", hr);
    hr = ISpatialAudioObject_SetVolume(front, 0.5f);
    CHECK(hr == S_OK, "SetVolume on a static object hr %#lx", hr);
    ISpatialAudioObjectRenderStream_EndUpdatingAudioObjects(stream);

    /* pass 2: object 2 is not updated and loses its resources */
    pass(stream, &dyn, &frames);
    for (i = 0; i < 2; ++i) ISpatialAudioObject_GetBuffer(obj[i], &buffer, &bytes);
    ISpatialAudioObject_GetBuffer(front, &buffer, &bytes);
    ISpatialAudioObjectRenderStream_EndUpdatingAudioObjects(stream);
    hr = ISpatialAudioObject_IsActive(obj[2], &active);
    CHECK(hr == S_OK && !active, "object that was not updated is inactive: hr %#lx active %d", hr, active);
    hr = ISpatialAudioObjectRenderStream_GetAvailableDynamicObjectCount(stream, &count);
    CHECK(hr == S_OK && count == 0, "it keeps its slot until it is released: hr %#lx count %u", hr, count);
    hr = ISpatialAudioObjectRenderStream_ActivateSpatialAudioObject(stream, AudioObjectType_Dynamic, &obj[3]);
    CHECK(hr == SPTLAUDCLNT_E_NO_MORE_OBJECTS, "no slot before the release hr %#lx", hr);

    /* pass 3: calls on the inactive object fail, object 1 ends */
    pass(stream, &dyn, &frames);
    CHECK(dyn == 0, "pass 3 available %u", dyn);
    hr = ISpatialAudioObject_GetBuffer(obj[2], &buffer, &bytes);
    CHECK(hr == SPTLAUDCLNT_E_RESOURCES_INVALIDATED, "GetBuffer on the inactive object hr %#lx", hr);
    hr = ISpatialAudioObject_SetPosition(obj[2], 1.0f, 0.0f, 0.0f);
    CHECK(hr == SPTLAUDCLNT_E_RESOURCES_INVALIDATED, "SetPosition on the inactive object hr %#lx", hr);
    ISpatialAudioObject_Release(obj[2]);
    hr = ISpatialAudioObjectRenderStream_ActivateSpatialAudioObject(stream, AudioObjectType_Dynamic, &obj[3]);
    CHECK(hr == S_OK, "activate while updating, after the release hr %#lx", hr);
    hr = ISpatialAudioObjectRenderStream_ActivateSpatialAudioObject(stream, AudioObjectType_Dynamic, &obj[4]);
    CHECK(hr == SPTLAUDCLNT_E_NO_MORE_OBJECTS, "no more objects hr %#lx", hr);
    ISpatialAudioObject_GetBuffer(obj[0], &buffer, &bytes);
    ISpatialAudioObject_GetBuffer(obj[3], &buffer, &bytes);
    ISpatialAudioObject_GetBuffer(front, &buffer, &bytes);
    hr = ISpatialAudioObject_SetVolume(obj[0], 2.0f);
    CHECK(hr == S_OK, "SetVolume above 1 (clamped) hr %#lx", hr);
    hr = ISpatialAudioObject_GetBuffer(obj[1], &buffer, &bytes);
    hr = ISpatialAudioObject_SetEndOfStream(obj[1], frames / 2);
    CHECK(hr == S_OK, "SetEndOfStream hr %#lx", hr);
    hr = ISpatialAudioObject_IsActive(obj[1], &active);
    CHECK(hr == S_OK && !active, "ended object is inactive: hr %#lx active %d", hr, active);
    hr = ISpatialAudioObject_SetVolume(obj[1], 1.0f);
    CHECK(hr == SPTLAUDCLNT_E_RESOURCES_INVALIDATED, "SetVolume on the ended object hr %#lx", hr);
    ISpatialAudioObjectRenderStream_EndUpdatingAudioObjects(stream);
    hr = ISpatialAudioObjectRenderStream_GetAvailableDynamicObjectCount(stream, &count);
    CHECK(hr == S_OK && count == 0, "an ended object keeps its slot: hr %#lx count %u", hr, count);

    ISpatialAudioObject_Release(obj[1]);
    hr = ISpatialAudioObjectRenderStream_GetAvailableDynamicObjectCount(stream, &count);
    CHECK(hr == S_OK && count == 1, "available after releasing the ended object: hr %#lx count %u", hr, count);
    ISpatialAudioObject_Release(obj[0]);
    hr = ISpatialAudioObjectRenderStream_GetAvailableDynamicObjectCount(stream, &count);
    CHECK(hr == S_OK && count == 2, "available after releasing an active object: hr %#lx count %u", hr, count);

    ISpatialAudioObjectRenderStream_Stop(stream);
    ISpatialAudioObject_Release(obj[3]);
    ISpatialAudioObject_Release(front);
    CHECK(ISpatialAudioObjectRenderStream_Release(stream) == 0, "stream released");

    printf("api failures %d\n", failures);
    return failures != 0;
}

int main(int argc, char **argv)
{
    IMMDeviceEnumerator *enumerator;
    IAudioFormatEnumerator *formats;
    WAVEFORMATEX *fmt;
    IMMDevice *device;
    HRESULT hr;
    int ret = 2;

    setvbuf(stdout, NULL, _IONBF, 0);
    if (argc < 2) { printf("usage: see the top of isac_probe.c\n"); return 2; }

    event = CreateEventW(NULL, FALSE, FALSE, NULL);
    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    hr = CoCreateInstance(&CLSID_MMDeviceEnumerator, NULL, CLSCTX_INPROC_SERVER, &IID_IMMDeviceEnumerator,
            (void **)&enumerator);
    if (FAILED(hr)) { printf("MMDeviceEnumerator hr %#lx\n", hr); return 2; }
    hr = IMMDeviceEnumerator_GetDefaultAudioEndpoint(enumerator, eRender, eMultimedia, &device);
    if (FAILED(hr)) { printf("GetDefaultAudioEndpoint hr %#lx\n", hr); return 2; }
    hr = IMMDevice_Activate(device, &IID_ISpatialAudioClient, CLSCTX_INPROC_SERVER, NULL, (void **)&sac);
    if (FAILED(hr)) { printf("Activate(ISpatialAudioClient) hr %#lx\n", hr); return 2; }

    hr = ISpatialAudioClient_GetSupportedAudioObjectFormatEnumerator(sac, &formats);
    if (FAILED(hr)) { printf("format enumerator hr %#lx\n", hr); return 2; }
    hr = IAudioFormatEnumerator_GetFormat(formats, 0, &fmt);
    if (FAILED(hr)) { printf("GetFormat hr %#lx\n", hr); return 2; }
    format = *fmt;
    format.cbSize = 0;
    printf("object format: tag %#x channels %u rate %lu bits %u\n", format.wFormatTag, format.nChannels,
            format.nSamplesPerSec, format.wBitsPerSample);

    if (!strcmp(argv[1], "info"))
        ret = do_info();
    else if (!strcmp(argv[1], "api"))
        ret = do_api();
    else if (!strcmp(argv[1], "static") && argc == 5)
        ret = play(strtoul(argv[2], NULL, 16), strtoul(argv[3], NULL, 16), 0, 0, 0, 0, 1.0f, FALSE,
                atoi(argv[4]), -1, 0, 0, 0, -1);
    else if (!strcmp(argv[1], "dynamic") && argc == 8)
        ret = play(strtoul(argv[2], NULL, 16), AudioObjectType_Dynamic, 4, atof(argv[3]), atof(argv[4]),
                atof(argv[5]), atof(argv[6]), TRUE, atoi(argv[7]), -1, 0, 0, 0, -1);
    else if (!strcmp(argv[1], "move") && argc == 9)
        ret = play(BED_7_1_4, AudioObjectType_Dynamic, 4, atof(argv[2]), atof(argv[3]), atof(argv[4]), 1.0f,
                FALSE, atoi(argv[8]), atoi(argv[8]) / 2, atof(argv[5]), atof(argv[6]), atof(argv[7]), -1);
    else if (!strcmp(argv[1], "eos") && argc == 3)
        ret = play(BED_7_1_4, AudioObjectType_FrontLeft, 0, 0, 0, 0, 1.0f, FALSE, 300, -1, 0, 0, 0,
                atoi(argv[2]));
    else
        printf("bad arguments\n");

    ISpatialAudioClient_Release(sac);
    IMMDevice_Release(device);
    IMMDeviceEnumerator_Release(enumerator);
    CoUninitialize();
    return ret;
}
