// The parts of Microsoft's driver framework (UMDF 2.15) and its extension for indirect displays (IddCx
// 1.2, and 1.10 where there is one) that the virtual monitor uses. With them here, building it takes no
// Windows Driver Kit.
#pragma once
#include <stddef.h>
#include <windows.h>
#include <winternl.h>
#include <dxgi1_5.h>
#include <d3d11.h>

#define OK(status) ((NTSTATUS)(status) >= 0)
#define ST_SUCCESS ((NTSTATUS)0)
#define ST_INVALID_PARAMETER ((NTSTATUS)0xC000000DL)
#define ST_INVALID_REQUEST ((NTSTATUS)0xC0000010L)
#define ST_TOO_SMALL ((NTSTATUS)0xC0000023L)
#define ST_NOT_READY ((NTSTATUS)0xC00000A3L)
#define ST_NOT_IMPLEMENTED ((NTSTATUS)0xC0000002L)

typedef struct WdfDevice_ *WDFDEVICE;
typedef struct WdfDriver_ *WDFDRIVER;
typedef struct WdfRequest_ *WDFREQUEST;
typedef struct WdfDeviceInit_ WDFDEVICE_INIT;
typedef struct IddAdapter_ *IDDCX_ADAPTER;
typedef struct IddMonitor_ *IDDCX_MONITOR;
typedef struct IddSwapChain_ *IDDCX_SWAPCHAIN;
typedef void (*Fn)(void);

// ---------------------------------------------------------------- binding

typedef struct {
    ULONG Major, Minor, Build;
} Version;

typedef struct {
    ULONG Size;
    const WCHAR *Component;
    Version Version;
    ULONG FuncCount;
    Fn **FuncTable; // where to put the address of the table
    void *Module;
} BindInfo;

typedef struct {
    ULONG Size;
    const WCHAR *ClassName;
    Version Version;
    Fn *FunctionTable; // filled in place
    ULONG FunctionTableCount;
    void *ClassBindInfo; // where to put the extension's globals
    void *Bind, *Unbind, *Module;
} ClassBindInfo;

typedef struct {
    ULONG Size;
    NTSTATUS (*VersionBind)(void *context, BindInfo *info, void **globals);
    Fn VersionUnbind;
    NTSTATUS (*VersionBindClass)(void *context, BindInfo *info, void *globals, ClassBindInfo *extension);
    Fn VersionUnbindClass;
    void *Trace;
    ULONG Flags;
} Loader;

static_assert(sizeof(BindInfo) == 0x30 && sizeof(ClassBindInfo) == 0x50 && sizeof(Loader) == 0x38, "layout");

// ---------------------------------------------------------------- framework

typedef struct {
    ULONG Size;
    void (*Cleanup)(void *);
    void (*Destroy)(void *);
    ULONG ExecutionLevel, SynchronizationScope; // 1: like the parent
    void *Parent;
    size_t ContextSizeOverride;
    const void *ContextTypeInfo;
} Attributes;

typedef struct {
    ULONG Size;
    NTSTATUS (*DeviceAdd)(WDFDRIVER, WDFDEVICE_INIT *);
    void (*Unload)(WDFDRIVER);
    ULONG InitFlags, PoolTag;
} DriverConfig;

typedef struct {
    ULONG Size;
    NTSTATUS (*D0Entry)(WDFDEVICE, ULONG before);
    void *D0EntryPostInterruptsEnabled;
    NTSTATUS (*D0Exit)(WDFDEVICE, ULONG after);
    void *Others[14];
} PowerCallbacks;

enum { D3_FINAL = 5 }; // where a device goes that is stopped or removed. When it only sleeps, it is 4

static_assert(sizeof(Attributes) == 0x38 && sizeof(DriverConfig) == 0x20 && sizeof(PowerCallbacks) == 0x90, "layout");

enum { // places in the framework's table
    WDF_DEVICE_INIT_SET_POWER_CALLBACKS = 19,
    WDF_DEVICE_CREATE = 25,
    WDF_DEVICE_CREATE_INTERFACE = 27,
    WDF_DRIVER_CREATE = 57,
    WDF_OBJECT_DELETE = 129,
    WDF_REQUEST_COMPLETE = 163,
    WDF_REQUEST_INPUT = 168,
    WDF_COUNT = 257
};

// ---------------------------------------------------------------- indirect displays

typedef struct {
    UINT Size, Major, Minor, Build;
    UINT64 Sku;
} EndpointVersion;

typedef struct {
    UINT Size, Transmission; // 3: some wire
    const WCHAR *FriendlyName, *ModelName, *ManufacturerName;
    EndpointVersion *Hardware, *Firmware;
    UINT Gamma; // 1: none
} Endpoint;

typedef struct {
    UINT Size, Flags;
    UINT64 MaxPixelRate; // 0: no limit
    UINT MaxMonitors;
    Endpoint Endpoint;
    UINT StaticReencodeCount;
} AdapterCaps;

typedef struct {
    WDFDEVICE Device;
    AdapterCaps *Caps;
    Attributes *Attributes;
} AdapterInit;

typedef struct {
    UINT Size, Type; // 1: EDID
    UINT DataSize;
    void *Data;
} Description;

typedef struct {
    UINT Size;
    DISPLAYCONFIG_VIDEO_OUTPUT_TECHNOLOGY Technology;
    UINT Connector;
    Description Description;
    GUID Container;
} MonitorInfo;

typedef struct {
    Attributes *Attributes;
    MonitorInfo *Info;
} MonitorCreate;

typedef struct {
    LUID Adapter;
    UINT Target;
} MonitorArrival;

typedef struct {
    UINT Size, Origin; // 1: from the description
    DISPLAYCONFIG_VIDEO_SIGNAL_INFO Signal;
} MonitorMode;

typedef struct {
    UINT Size;
    DISPLAYCONFIG_TARGET_MODE Signal;
    UINT64 Bandwidth;
} TargetMode;

typedef struct {
    Description Description;
    UINT Count;
    MonitorMode *Modes;
} ParseIn;

typedef struct {
    UINT Count, Preferred;
} ParseOut;

typedef struct {
    Description Description;
    UINT Count;
    TargetMode *Modes;
} QueryIn;

typedef struct {
    UINT Count;
} QueryOut;

typedef struct {
    UINT Size, Xor; // 2: fully supported
    BOOL Alpha;
    UINT MaxX, MaxY;
} CursorCaps;

typedef struct {
    CursorCaps Caps;
    HANDLE Changed;
} CursorSetup;

typedef struct {
    IDDCX_SWAPCHAIN Chain;
    HANDLE Available;
    LUID Render;
} SwapChainIn;

typedef struct {
    UINT Size, Number, DirtyRects, MoveRegions;
    BOOL Protected;
    UINT64 PresentTime;
    IDXGIResource *Surface;
} Buffer;

// From 1.10 on, for HDR.

typedef struct {
    UINT Rgb, YCbCr444, YCbCr422, YCbCr420; // 2: 8 bits, 4: 10 bits
} Depths;

typedef struct {
    UINT Size, Origin;
    DISPLAYCONFIG_VIDEO_SIGNAL_INFO Signal;
    Depths Depths;
} MonitorMode2;

typedef struct {
    UINT Size;
    DISPLAYCONFIG_TARGET_MODE Signal;
    UINT64 Bandwidth;
    Depths Depths;
} TargetMode2;

typedef struct {
    Description Description;
    UINT Count;
    MonitorMode2 *Modes;
} ParseIn2;

typedef struct {
    Description Description;
    UINT Count;
    TargetMode2 *Modes;
} QueryIn2;

typedef struct {
    UINT Caps; // 1: wide colours, 2: HDR
    Depths Dithering;
} TargetInfo;

typedef struct {
    UINT Size;
    BOOL ToMemory;
} NextIn;

typedef struct {
    UINT Size, Valid, Number, DirtyRects;
    BOOL Protected;
    UINT64 PresentTime;
    IDXGIResource *Surface;
    DXGI_COLOR_SPACE_TYPE Space;
    UINT White;
    struct { UINT Size, Pitch, Height, Width; DXGI_FORMAT Format; void *Data; } Memory;
    struct { UINT Type; USHORT Numbers[12]; } Hdr;
} Buffer2;

typedef struct {
    ULONG Size;
    void (*DeviceIoControl)(WDFDEVICE, WDFREQUEST, size_t out, size_t in, ULONG code);
    NTSTATUS (*ParseDescription)(const ParseIn *, ParseOut *);
    NTSTATUS (*AdapterReady)(IDDCX_ADAPTER, const NTSTATUS *);
    NTSTATUS (*CommitModes)(IDDCX_ADAPTER, const void *);
    NTSTATUS (*DefaultModes)(IDDCX_MONITOR, const void *, ParseOut *);
    NTSTATUS (*QueryModes)(IDDCX_MONITOR, const QueryIn *, QueryOut *);
    NTSTATUS (*AssignSwapChain)(IDDCX_MONITOR, const SwapChainIn *);
    NTSTATUS (*UnassignSwapChain)(IDDCX_MONITOR);
    void *I2c[2];
    NTSTATUS (*SetGamma)(IDDCX_MONITOR, const void *);
    void *Others[8];
    // From here on not in 1.2.
    void *PhysicalSize;
    NTSTATUS (*ParseDescription2)(const ParseIn2 *, ParseOut *);
    NTSTATUS (*TargetInfo)(IDDCX_ADAPTER, const void *, TargetInfo *);
    NTSTATUS (*CommitModes2)(IDDCX_ADAPTER, const void *);
    NTSTATUS (*DefaultHdr)(IDDCX_MONITOR, const void *);
    NTSTATUS (*QueryModes2)(IDDCX_MONITOR, const QueryIn2 *, QueryOut *);
} ClientConfig;

enum { CONFIG_1_2 = offsetof(ClientConfig, PhysicalSize) };
enum { TAKES_HDR = 0x40 }; // AdapterCaps.Flags

static_assert(sizeof(AdapterCaps) == 0x58 && sizeof(MonitorInfo) == 0x38 && sizeof(MonitorMode) == 0x38 && sizeof(TargetMode) == 0x40, "layout");
static_assert(sizeof(ParseIn) == 0x28 && sizeof(SwapChainIn) == 0x18 && sizeof(Buffer) == 0x28 && CONFIG_1_2 == 0xA0, "layout");
static_assert(sizeof(MonitorMode2) == 0x48 && sizeof(TargetMode2) == 0x50 && sizeof(Buffer2) == 0x70 && sizeof(ClientConfig) == 0xD0, "layout");

enum { // places in the extension's table
    IDD_DEVICE_INIT_CONFIG = 0,
    IDD_DEVICE_INITIALIZE = 1,
    IDD_ADAPTER_INIT = 2,
    IDD_MONITOR_CREATE = 3,
    IDD_MONITOR_ARRIVAL = 4,
    IDD_MONITOR_DEPARTURE = 5,
    IDD_MONITOR_CURSOR = 8,
    IDD_CHAIN_SET_DEVICE = 10,
    IDD_CHAIN_NEXT = 11,
    IDD_CHAIN_DONE = 14,
    IDD_COUNT_1_2 = 23,
    IDD_CHAIN_NEXT2 = 31,
    IDD_COUNT = 36
};
