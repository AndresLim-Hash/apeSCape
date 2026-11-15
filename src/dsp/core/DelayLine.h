// Retardo entero de tamaño fijo, reservado al preparar. Lo usan los modos con anticipación (lookahead).
#pragma once

#include <vector>

namespace ape
{
class DelayLine
{
public:
    void prepare (int maxDelaySamples)
    {
        buffer.assign ((size_t) maxDelaySamples + 1, 0.0f);
        writeIndex = 0;
    }

    void reset() noexcept { std::fill (buffer.begin(), buffer.end(), 0.0f); }

    float process (float input, int delaySamples) noexcept
    {
        const int length = (int) buffer.size();
        buffer[(size_t) writeIndex] = input;
        int readIndex = writeIndex - delaySamples;
        if (readIndex < 0)
            readIndex += length;
        if (++writeIndex == length)
            writeIndex = 0;
        return buffer[(size_t) readIndex];
    }

private:
    std::vector<float> buffer { 0.0f };
    int writeIndex = 0;
};
}
