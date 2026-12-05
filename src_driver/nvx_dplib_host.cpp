/* Minimal C++ allocation bridge for the upstream DisplayPort library. */
#include <nvtypes.h>
#include <stddef.h>
#include <new>

extern "C" void *nvx_rm_alloc(NvLength bytes);
extern "C" void nvx_rm_free(void *pointer);

void *operator new(size_t bytes)
{
    return nvx_rm_alloc((NvLength)bytes);
}

void *operator new[](size_t bytes)
{
    return nvx_rm_alloc((NvLength)bytes);
}

void *operator new(size_t bytes, const std::nothrow_t &) noexcept
{
    return nvx_rm_alloc((NvLength)bytes);
}

void *operator new[](size_t bytes, const std::nothrow_t &) noexcept
{
    return nvx_rm_alloc((NvLength)bytes);
}

void operator delete(void *pointer) noexcept
{
    nvx_rm_free(pointer);
}

void operator delete[](void *pointer) noexcept
{
    nvx_rm_free(pointer);
}

void operator delete(void *pointer, const std::nothrow_t &) noexcept
{
    nvx_rm_free(pointer);
}

void operator delete[](void *pointer, const std::nothrow_t &) noexcept
{
    nvx_rm_free(pointer);
}
