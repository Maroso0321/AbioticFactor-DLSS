#pragma once
#include "game.h"
namespace abf {
// The movie/loading loop can present before FEngineLoop::Tick. Pace the actual
// viewport as well as t.MaxFPS. Never catch up with bursts after a stall.
class LabLimiter {
    HANDLE timer=CreateWaitableTimerExW(nullptr,nullptr,CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,TIMER_ALL_ACCESS);
    LARGE_INTEGER freq{};
    long long last=0;
    std::mutex mutex;
public:
    LabLimiter(){ QueryPerformanceFrequency(&freq); }
    ~LabLimiter(){ if(timer)CloseHandle(timer); }
    LARGE_INTEGER wait(){
        std::lock_guard<std::mutex> lock(mutex);
        LARGE_INTEGER now{};
        const auto deadline=last+(freq.QuadPart+29)/30;
        for(;;){
            QueryPerformanceCounter(&now);
            auto delta=deadline-now.QuadPart;
            if(!last||delta<=0) break;
            LARGE_INTEGER due{};
            due.QuadPart=-std::max<long long>(1,delta*10000000/freq.QuadPart);
            if(!timer||!SetWaitableTimer(timer,&due,0,nullptr,nullptr,FALSE)
               ||WaitForSingleObject(timer,100)!=WAIT_OBJECT_0)
                Sleep(DWORD(1+delta*1000/freq.QuadPart));
        }
        last=now.QuadPart;
        return now;
    }
};
}
