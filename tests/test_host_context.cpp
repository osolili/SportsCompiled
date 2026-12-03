#include "host_context.h"

#include <cassert>
#include <vector>

namespace {

struct FiberArgs {
    HostContext::Handle scheduler = nullptr;
    std::vector<int>* log = nullptr;
};

void WorkerEntry(void* arg) {
    auto* state = static_cast<FiberArgs*>(arg);
    state->log->push_back(2);
    HostContext::Switch(state->scheduler);
    state->log->push_back(4);
    HostContext::Switch(state->scheduler);
}

void TestHostContextCooperativeSwitch() {
    HostContext::Handle scheduler = nullptr;
    assert(HostContext::InitializeScheduler(&scheduler));
    assert(scheduler != nullptr);
    assert(HostContext::IsCurrent(scheduler));

    std::vector<int> log;
    log.push_back(1);
    FiberArgs args{scheduler, &log};
    HostContext::Handle worker = HostContext::Create(256u * 1024u, &WorkerEntry, &args);
    assert(worker != nullptr);

    HostContext::Switch(worker);
    assert(HostContext::IsCurrent(scheduler));
    log.push_back(3);

    HostContext::Switch(worker);
    assert(HostContext::IsCurrent(scheduler));
    log.push_back(5);

    HostContext::Destroy(worker);
    HostContext::ShutdownScheduler(scheduler);

    const std::vector<int> expected{1, 2, 3, 4, 5};
    assert(log == expected);
}

} // namespace

int main() {
    TestHostContextCooperativeSwitch();
    return 0;
}
