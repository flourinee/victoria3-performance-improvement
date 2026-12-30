#pragma once
// Ordered test builds only. The game enumerates identical model names and
// PCI device IDs. Compare the actual DXGI LUID at the native index selection.
#include <dxgi.h>
extern "C" {
void test_dxgi_pick();
void* test_dxgi_next{};
static unsigned long long test_target{};
int test_dxgi_index(IDXGIAdapter1* card,int index){
    DXGI_ADAPTER_DESC1 desc{};
    if(!card || FAILED(card->GetDesc1(&desc)))return -1;
    unsigned long long luid{};
    std::memcpy(&luid,&desc.AdapterLuid,sizeof(luid));
    return luid==test_target?index:-1;
}
}
static bool test_dxgi_prepare(unsigned char* image){
    wchar_t key[32]{};
    auto length=GetEnvironmentVariableW(L"V3PERF_BENCH_DXGI",key,32);
    if(!length)return true;
    if(length!=16)return false;
    for(int j=0;j<16;j++){
        if(key[j]>='0' && key[j]<='9')test_target=test_target*16+key[j]-'0';
        else if(key[j]>='a' && key[j]<='f')test_target=test_target*16+key[j]-'a'+10;
        else return false;
    }
    if(!test_target)return false;
    if(std::memcmp(image+0x3c8ed4d,"\x41\x8b\x47\x10\x85\xc0\x78\x0e\x3b\xc7\x75\x0a\x48\x8b\xb4\x24\x28\x05\x00\x00\xeb\x0e\x48\x8b",24))return false;
    if(std::memcmp(image+0x3c8ebdd,"\xff\x50\x60\x3d\x02\x00\x7a\x88\x0f\x84\xab\x01\x00\x00\x0f\x1f\x44\x00\x00\x44\x89\xa4\x24\x30",24))return false;
    if(std::memcmp(image+0x3c8ed88,"\xff\x50\x60\x3d\x02\x00\x7a\x88\x0f\x85\x5a\xfe\xff\xff\x41\x8b\xc4\x48\x85\xf6\x0f\x94\xc0\x89",24))return false;
    if(std::memcmp(image+0x3c8edf2,"\xff\x15\x90\x15\x8e\x00\x45\x8b\xe5\x48\x8d\x3d\x7e\xc6\xb7\xfc\x4c\x8d\x3d\xbf\xde\xe9\x00\xc5",24))return false;
    void* original{};
    test_dxgi_next=image+0x3c8ed53;
    return MH_CreateHook(image+0x3c8ed4d,reinterpret_cast<void*>(test_dxgi_pick),&original)==MH_OK;
}
