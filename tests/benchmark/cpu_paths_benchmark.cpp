#include <benchmark/benchmark.h>
#include "common/Tags.hpp"
#include "common/components/Layout.hpp"
#include "systems/AnchorSolver.hpp"
#include "systems/AnchorDependencyIndex.hpp"
#include "managers/BatchManager.hpp"
#include "utils/Registry.hpp"

namespace
{
struct Scene
{
    ui::Registry registry;
    entt::entity root;
    explicit Scene(int count, bool chain)
    {
        root = registry.create();
        registry.emplace<ui::components::RootTag>(root);
        registry.emplace<ui::components::Position>(root);
        registry.emplace<ui::components::Size>(root).size = {800, 600};
        auto previous = root;
        for (int i = 0; i < count; ++i)
        {
            auto entity = registry.create();
            registry.emplace<ui::components::Hierarchy>(entity).parent = root;
            registry.emplace<ui::components::Position>(entity);
            registry.emplace<ui::components::Size>(entity).size = {80, 40};
            registry.emplace<ui::components::Anchors>(entity).value = ui::AnchorSet::Fill(
                chain && i > 0 ? ui::AnchorTarget::Sibling(static_cast<ui::entity>(previous))
                               : ui::AnchorTarget::Parent());
            previous = entity;
        }
    }
};

void Solve(benchmark::State& state)
{
    Scene scene(static_cast<int>(state.range(0)), state.range(1) != 0);
    ui::systems::AnchorSolver solver(scene.registry);
    (void)solver.solve(scene.root);
    for (auto _ : state)
    {
        auto changed = solver.solve(scene.root);
        benchmark::DoNotOptimize(changed.data());
        benchmark::ClobberMemory();
    }
}

void Index(benchmark::State& state)
{
    Scene scene(static_cast<int>(state.range(0)), state.range(1) != 0);
    ui::systems::AnchorDependencyIndex index;
    for (auto _ : state)
    {
        index.Rebuild(scene.registry);
        benchmark::DoNotOptimize(index.AnchorsOfRoot(scene.root));
        benchmark::ClobberMemory();
    }
}

// Counts upstream PMR allocations, not process allocations or working set.
struct CountingResource : std::pmr::memory_resource
{
    std::size_t calls = 0, bytes = 0, live = 0, peak = 0;
    void* do_allocate(std::size_t size, std::size_t align) override
    {
        ++calls; bytes += size; live += size; peak = std::max(peak, live);
        return std::pmr::new_delete_resource()->allocate(size, align);
    }
    void do_deallocate(void* ptr, std::size_t size, std::size_t align) override
    {
        live -= size;
        std::pmr::new_delete_resource()->deallocate(ptr, size, align);
    }
    bool do_is_equal(const std::pmr::memory_resource& other) const noexcept override { return this == &other; }
};

void Frame(ui::managers::BatchManager& manager, int batches, int quads)
{
    manager.clear();
    ui::render::UiPushConstants constants{};
    for (int b = 0; b < batches; ++b)
    {
        manager.beginBatch(nullptr, SDL_Rect{b, 0, 800, 600}, constants);
        for (int q = 0; q < quads; ++q)
            manager.addRect({float(q), 0}, {10, 10}, {1, 1, 1, 1});
    }
    manager.optimize();
    benchmark::DoNotOptimize(manager.getBatches().data());
    benchmark::ClobberMemory();
}

void Batch(benchmark::State& state)
{
    CountingResource resource;
    auto* previous = std::pmr::set_default_resource(&resource);
    {
        ui::managers::BatchManager manager;
        const int batches = static_cast<int>(state.range(0));
        const int quads = static_cast<int>(state.range(1));
        if (state.range(2) == 0) Frame(manager, batches, quads);
        resource.calls = resource.bytes = 0;
        for (auto _ : state)
        {
            if (state.range(2) == 1)
            {
                ui::managers::BatchManager cold;
                Frame(cold, batches, quads);
            }
            else Frame(manager, batches, quads);
        }
        state.counters["upstream_calls/frame"] = double(resource.calls) / double(state.iterations());
        state.counters["upstream_bytes/frame"] = double(resource.bytes) / double(state.iterations());
        state.counters["peak_bytes"] = double(resource.peak);
    }
    std::pmr::set_default_resource(previous);
}

BENCHMARK(Solve)->Args({32, 0})->Args({32, 1})->Args({2048, 0})->Args({2048, 1});
BENCHMARK(Index)->Args({32, 0})->Args({32, 1})->Args({2048, 0})->Args({2048, 1});
BENCHMARK(Batch)->Args({1, 16, 0})->Args({1, 4096, 0})->Args({256, 16, 0})
    ->Args({1, 16, 1})->Args({1, 4096, 1})->Args({256, 16, 1});
}