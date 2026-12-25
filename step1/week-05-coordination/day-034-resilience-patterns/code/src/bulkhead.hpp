// bulkhead.hpp
//
// 舱壁隔离（Bulkhead）：RAII 并发名额许可与按服务名隔离的注册表。

#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>

namespace archdesign {

class Bulkhead {
public:
    class Permit {
    public:
        Permit() = default;
        explicit Permit(Bulkhead* owner);
        Permit(const Permit&) = delete;
        Permit& operator=(const Permit&) = delete;
        Permit(Permit&& other) noexcept;
        Permit& operator=(Permit&& other) noexcept;
        ~Permit();

        void release();

    private:
        Bulkhead* owner_ = nullptr;
    };

    explicit Bulkhead(int max_concurrent);

    std::optional<Permit> try_acquire();
    int in_flight() const;
    int max_concurrent() const;
    std::uint64_t rejected_count() const;

private:
    friend class Permit;
    void release_slot();

    int max_concurrent_;
    int in_flight_ = 0;
    std::uint64_t rejected_count_ = 0;
};

class BulkheadRegistry {
public:
    void register_pool(const std::string& service, int max_concurrent);
    Bulkhead& get(const std::string& service);

private:
    std::map<std::string, std::unique_ptr<Bulkhead>> pools_;
};

}  // namespace archdesign
