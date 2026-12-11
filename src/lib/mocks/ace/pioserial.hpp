#pragma once

#include "ace/constants.hpp"
#include "ace/coreutils.hpp"
#include "ace/models.hpp"

#include "etl/array_view.h"
#include "etl/delegate.h"

class PioSerial
{
public:
    using CallBackFunction = etl::delegate<void(const etl::array_view<char> &)>;

    PioSerial(uint8_t rx, uint8_t tx, uint32_t baudrate, CallBackFunction callback)
    {
        (void)rx;
        (void)tx;
        (void)baudrate;
        (void)callback;
    }

    GATAS::PostConstruct postConstruct()
    {
        return GATAS::PostConstruct::OK;
    }

    void releaseUnstarted()
    {
    }

    void start()
    {
    }
};
