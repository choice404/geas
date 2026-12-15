// GeasFuture, the receipt of one fulfillment and the pool's task in one
// struct. The core owns this file and future.cpp: the fields below are the
// skeleton the receipt calls read, the rest of the task arrives with the
// pool. The future lock ranks below the instance and the runtime
#pragma once

#include <geas/geas.h>

#include <cstdint>

#include "sync.hpp"

struct GeasFuture {
    GeasFuture* next;
    GeasContract* c;
    uint32_t pidx;
    GeasStatus status;
    // Completion is published once, atomically
    uint32_t done;
    uint32_t waited;
    GeasValue value;
    uint32_t refcnt;
    geas::rt::Mutex mu;
    geas::rt::CondVar cv;

    // ---- the core's fields from here on ----
};
