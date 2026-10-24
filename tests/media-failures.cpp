// Offline transport diagnostics regression. WinHTTP send/receive/read APIs
// are replaced in this translation unit; no HTTP request leaves the process.
#include "../BrowserInternal.h"
#include "../BrowserMediaTransport.h"
#include <winhttp.h>
#include <cassert>
#include <cstdio>
#include <cwchar>
static int faultMode;
BOOL WINAPI FaultSend(HINTERNET,LPCWSTR,DWORD,LPVOID,DWORD,DWORD,DWORD_PTR) {
    if(faultMode==0){SetLastError(ERROR_WINHTTP_TIMEOUT);return FALSE;}return TRUE;
}
BOOL WINAPI FaultReceive(HINTERNET,LPVOID) {
    if(faultMode==1){SetLastError(ERROR_WINHTTP_TIMEOUT);return FALSE;}return TRUE;
}
BOOL WINAPI FaultHeaders(HINTERNET,DWORD info,LPCWSTR,LPVOID buffer,LPDWORD,LPDWORD) {
    if(info&WINHTTP_QUERY_FLAG_NUMBER)*static_cast<DWORD*>(buffer)=faultMode==2?200:206;
    else std::wcscpy(static_cast<wchar_t*>(buffer),faultMode==5?L"bytes 10-1023/4096":L"bytes 0-1023/4096");
    return TRUE;
}
BOOL WINAPI FaultRead(HINTERNET,LPVOID,DWORD,LPDWORD received) {
    *received=0;if(faultMode==4)return TRUE;SetLastError(ERROR_WINHTTP_TIMEOUT);return FALSE;
}
#define WinHttpSendRequest FaultSend
#define WinHttpReceiveResponse FaultReceive
#define WinHttpQueryHeaders FaultHeaders
#define WinHttpReadData FaultRead
#include "../BrowserMediaTransport.cpp"
int main() {
    const char* stages[]={"send","receive-headers","http-status","read-body","truncated-body","range-validation"};
    for(faultMode=0;faultMode<6;++faultMode){
        atlas_browser::MediaTransport transport;
        auto read=std::make_shared<atlas_browser::MediaRead>();
        // API shims above prevent all network sends. This URL is never fetched.
        read->url=L"https://diagnostic.bilivideo.com/fixture";read->end=1023;read->generation=transport.Generation();
        assert(transport.Submit(read));
        for(int i=0;i<1000&&!read->complete;i++)Sleep(2);
        assert(read->complete);assert(read->result.status==502);
        assert(std::string(read->result.failure)==stages[faultMode]);
        assert(read->result.upstreamStatus==(faultMode<2?0:faultMode==2?200:206));
        assert(read->result.nativeError==((faultMode==0||faultMode==1||faultMode==3)?ERROR_WINHTTP_TIMEOUT:0));
        assert(read->result.bytes.empty());
        std::printf("PASS: mode=%d stage=%s upstream=%u win32=%u mapped=%u\n",faultMode,read->result.failure,read->result.upstreamStatus,read->result.nativeError,read->result.status);
    }
}
