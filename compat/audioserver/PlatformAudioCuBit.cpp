/*
 * CuBit Ladybird port
 * Copyright (C) 2026 Jon Andrew
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * AudioServer platform backend for CuBit: plays 48 kHz stereo PCM through
 * CuBit's mixer service (CuBit.Audio via cubit_audio_bridge.adb). When the
 * mixer service is absent (e.g. headless KVM runs without audio hardware),
 * create_platform_playback_stream rejects cleanly and AudioServer::Tabs
 * falls back to Ladybird's wall-clock-paced NullPlaybackStream.
 */
#include <AK/Atomic.h>
#include <AK/ConditionVariable.h>
#include <AK/Math.h>
#include <AK/Mutex.h>
#include <AK/Time.h>
#include <AudioServer/PlatformAudio.h>
#include <LibCore/EventLoop.h>
#include <LibThreading/Thread.h>
#include <stdint.h>
#include <unistd.h>

extern "C" {
__attribute__((weak)) int cubit_audio_open(uint32_t sample_rate, uint16_t channels);
__attribute__((weak)) unsigned cubit_audio_write(void const* data, unsigned frames);
__attribute__((weak)) unsigned cubit_audio_ring_free(void);
__attribute__((weak)) int64_t cubit_audio_queued(void);
__attribute__((weak)) int64_t cubit_audio_capacity(void);
__attribute__((weak)) void cubit_audio_start(void);
__attribute__((weak)) void cubit_audio_pause(void);
__attribute__((weak)) void cubit_audio_stop(void);
__attribute__((weak)) void cubit_audio_set_volume(uint32_t fixed_16_16);
__attribute__((weak)) void cubit_audio_close(void);
}

namespace Audio {

namespace {

constexpr u32 CUBIT_SAMPLE_RATE = 48'000;
constexpr u16 CUBIT_CHANNELS = 2;
constexpr size_t PERIOD_FRAMES = 480; // 10 ms at 48 kHz
constexpr size_t PERIOD_SAMPLES = PERIOD_FRAMES * CUBIT_CHANNELS;

int16_t float_to_s16(float sample)
{
    if (sample >= 1.0f)
        return 32767;
    if (sample <= -1.0f)
        return -32768;
    return static_cast<int16_t>(sample * 32767.0f);
}

class PlaybackStreamCuBit final : public PlaybackStream {
public:
    class State final : public AtomicRefCounted<State> {
    public:
        State(OutputState initial_state, u32 target_latency_ms, AudioDataRequestCallback callback)
            : m_callback(move(callback))
            , m_target_frames(max<i64>(PERIOD_FRAMES, static_cast<i64>(CUBIT_SAMPLE_RATE) * target_latency_ms / 1000))
            , m_state(initial_state == OutputState::Playing ? StreamState::Playing : StreamState::Suspended)
        {
        }

        ~State()
        {
            stop();
        }

        void start_thread()
        {
            if (m_state == StreamState::Playing)
                cubit_audio_start();
            auto thread = MUST(Threading::Thread::try_create("CuBit Audio Output"sv, [self = NonnullRefPtr(*this)] {
                return self->thread_main();
            }));
            thread->start();
            thread->detach();
        }

        NonnullRefPtr<Core::ThreadedPromise<void>> resume()
        {
            auto promise = Core::ThreadedPromise<void>::create();
            {
                MutexLocker locker(m_mutex);
                if (m_state == StreamState::Stopped) {
                    promise->reject(Error::from_string_literal("CuBit playback stream has stopped"));
                    return promise;
                }
                m_state = StreamState::Playing;
                m_awaiting_data = false;
                cubit_audio_start();
                m_wake.signal();
            }
            promise->resolve();
            return promise;
        }

        NonnullRefPtr<Core::ThreadedPromise<void>> drain_buffer_and_suspend()
        {
            auto promise = Core::ThreadedPromise<void>::create();
            {
                MutexLocker locker(m_mutex);
                if (m_state == StreamState::Stopped) {
                    promise->reject(Error::from_string_literal("CuBit playback stream has stopped"));
                    return promise;
                }
                m_state = StreamState::Suspended;
                cubit_audio_pause();
                m_wake.signal();
            }
            promise->resolve();
            return promise;
        }

        NonnullRefPtr<Core::ThreadedPromise<void>> discard_buffer_and_suspend()
        {
            auto promise = Core::ThreadedPromise<void>::create();
            {
                MutexLocker locker(m_mutex);
                if (m_state == StreamState::Stopped) {
                    promise->reject(Error::from_string_literal("CuBit playback stream has stopped"));
                    return promise;
                }
                m_state = StreamState::Suspended;
                cubit_audio_stop();
                m_wake.signal();
            }
            promise->resolve();
            return promise;
        }

        void notify_data_available()
        {
            MutexLocker locker(m_mutex);
            m_awaiting_data = false;
            m_wake.signal();
        }

        NonnullRefPtr<Core::ThreadedPromise<void>> set_volume(double volume)
        {
            auto promise = Core::ThreadedPromise<void>::create();
            double clamped = clamp(volume, 0.0, 2.0);
            uint32_t fixed = static_cast<uint32_t>(clamped * 65536.0);
            {
                MutexLocker locker(m_mutex);
                if (m_state == StreamState::Stopped) {
                    promise->reject(Error::from_string_literal("CuBit playback stream has stopped"));
                    return promise;
                }
                cubit_audio_set_volume(fixed);
            }
            promise->resolve();
            return promise;
        }

        void stop()
        {
            {
                MutexLocker locker(m_mutex);
                if (m_state == StreamState::Stopped)
                    return;
                m_state = StreamState::Stopped;
                m_wake.broadcast();
            }
        }

    private:
        enum class StreamState {
            Playing,
            Suspended,
            Stopped,
        };

        int thread_main()
        {
            float float_buf[PERIOD_SAMPLES];
            int16_t pcm_buf[PERIOD_SAMPLES];

            for (;;) {
                {
                    MutexLocker locker(m_mutex);
                    while (m_state == StreamState::Suspended || (m_state == StreamState::Playing && m_awaiting_data))
                        m_wake.wait();
                    if (m_state == StreamState::Stopped)
                        break;
                }

                // Keep the 12 KiB mixer client ring topped up: only pace when
                // the client ring has less than one period of free space (zero
                // syscalls via shared-memory ring header). Use total queued
                // frames (ring + HDA device) only for the play_at timestamp.
                if (cubit_audio_ring_free && cubit_audio_ring_free() < PERIOD_FRAMES) {
                    usleep(2'000);
                    continue;
                }

                i64 queued = cubit_audio_queued();
                if (queued < 0)
                    queued = 0;

                auto play_at = MonotonicTime::now_coarse()
                    + AK::Duration::from_nanoseconds(queued * 1'000'000'000LL / CUBIT_SAMPLE_RATE);
                auto written_floats = m_callback(Span<float> { float_buf, PERIOD_SAMPLES }, play_at);
                size_t frames = written_floats.size() / CUBIT_CHANNELS;
                if (frames == 0) {
                    MutexLocker locker(m_mutex);
                    if (m_state == StreamState::Playing)
                        m_awaiting_data = true;
                    continue;
                }

                for (size_t i = 0; i < frames * CUBIT_CHANNELS; ++i)
                    pcm_buf[i] = float_to_s16(written_floats[i]);

                size_t offset = 0;
                while (offset < frames) {
                    {
                        MutexLocker locker(m_mutex);
                        if (m_state != StreamState::Playing)
                            break;
                    }
                    unsigned wrote = cubit_audio_write(pcm_buf + offset * CUBIT_CHANNELS, static_cast<unsigned>(frames - offset));
                    if (wrote == 0) {
                        usleep(2'000);
                        continue;
                    }
                    offset += wrote;
                }
            }

            cubit_audio_close();
            return 0;
        }

        AudioDataRequestCallback m_callback;
        i64 m_target_frames { 0 };
        Mutex m_mutex;
        ConditionVariable m_wake { m_mutex };
        StreamState m_state { StreamState::Suspended };
        bool m_awaiting_data { false };
    };

    explicit PlaybackStreamCuBit(NonnullRefPtr<State> state)
        : m_state(move(state))
    {
    }

    ~PlaybackStreamCuBit() override
    {
        m_state->stop();
    }

    SampleSpecification sample_specification() const override
    {
        return { CUBIT_SAMPLE_RATE, ChannelMap::stereo() };
    }

    StringView name() const override { return "CuBit"sv; }

    NonnullRefPtr<Core::ThreadedPromise<void>> resume() override { return m_state->resume(); }
    NonnullRefPtr<Core::ThreadedPromise<void>> drain_buffer_and_suspend() override { return m_state->drain_buffer_and_suspend(); }
    NonnullRefPtr<Core::ThreadedPromise<void>> discard_buffer_and_suspend() override { return m_state->discard_buffer_and_suspend(); }
    void notify_data_available() override { m_state->notify_data_available(); }
    NonnullRefPtr<Core::ThreadedPromise<void>> set_volume(double volume) override { return m_state->set_volume(volume); }
    void set_on_output_lost(Function<void()>) override { }

private:
    NonnullRefPtr<State> m_state;
};

}

NonnullRefPtr<PlaybackStream::CreatePromise> create_platform_playback_stream(
    OutputState initial_output_state, u32 target_latency_ms, PlaybackStream::AudioDataRequestCallback data_request_callback)
{
    if (!cubit_audio_open || cubit_audio_open(CUBIT_SAMPLE_RATE, CUBIT_CHANNELS) == 0)
        return PlaybackStream::CreatePromise::rejected(Error::from_string_literal("CuBit mixer service is not available"));

    auto state = make_ref_counted<PlaybackStreamCuBit::State>(initial_output_state, target_latency_ms, move(data_request_callback));
    auto stream = adopt_ref(*new PlaybackStreamCuBit(state));
    state->start_thread();
    auto promise = PlaybackStream::CreatePromise::construct();
    promise->resolve(stream);
    return promise;
}

NonnullRefPtr<RecordStream::CreatePromise> create_platform_record_stream(
    SampleSpecification const&, u32, StringView, RecordStream::RecordCallback)
{
    return RecordStream::CreatePromise::rejected(Error::from_string_literal("Audio capture is not supported on CuBit"));
}

void watch_platform_audio_devices(AudioDeviceListCallback on_device_list)
{
    on_device_list(AudioDeviceEnumeration {});
}

}
