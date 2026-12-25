#pragma once
#include "canopy/usb_transport.h"
#include <mutex>

namespace canopy {
struct ISlcanBackend {
    virtual ~ISlcanBackend() = default;
    virtual std::vector<AdapterDescriptor> enumerate() = 0;
    virtual bool open(const std::string& id, CanBitrateConfig cfg) = 0;
    virtual void close() = 0;
    virtual int send(const CanFrame&) = 0;
    virtual int receive(CanFrame&, uint32_t timeout_ms) = 0;
    virtual uint64_t take_rx_drops() = 0;
    virtual bool is_open() const = 0;
};

class SlcanBackend final : public ISlcanBackend {
public:
    ~SlcanBackend() override;
    std::vector<AdapterDescriptor> enumerate() override;
    bool open(const std::string&, CanBitrateConfig) override;
    void close() override;
    int send(const CanFrame&) override;
    int receive(CanFrame&, uint32_t timeout_ms) override;
    uint64_t take_rx_drops() override;
    bool is_open() const override;

private:
    struct Connection;
    mutable std::mutex mutex_;
    std::shared_ptr<Connection> connection_;
    void close_locked();
};
} // namespace canopy
