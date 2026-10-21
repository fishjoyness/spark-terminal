#pragma once

namespace spark::network {

// Coalesces repeated requests while one bootstrap is pending or running.
// The connectivity worker uses this only for the post-pair bootstrap; routine
// dashboard/bootstrap synchronization remains owned by DeviceApiProvider.
class BootstrapRequestLatch {
public:
    bool request()
    {
        if (pending_ || running_) return false;
        pending_ = true;
        return true;
    }

    bool take()
    {
        if (!pending_) return false;
        pending_ = false;
        running_ = true;
        return true;
    }

    void complete() { running_ = false; }
    bool pending() const { return pending_; }
    bool running() const { return running_; }

private:
    bool pending_ = false;
    bool running_ = false;
};

}  // namespace spark::network
