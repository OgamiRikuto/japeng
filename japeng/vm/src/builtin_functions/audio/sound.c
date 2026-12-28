#include <SDL3/SDL.h>
#include <math.h>
#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include "vm.h"
#include "vm_class.h"
#include "object.h"

#define PI_F 3.14159265358979323846f
#define TONE_POOL_SIZE 16
#define SUSTAIN_VOICES 16
#define SAMPLE_RATE 44100

extern void vm_define_static_native(ObjClass* klass, const char* name, NativeFn func);

typedef struct {
    SDL_AudioStream* stream;
    Uint8*           wav_data;
    Uint32           wav_len;
} NativeSound;

typedef struct {
    SDL_AudioStream* stream;
    bool             active;
    bool             releasing;
    float            freq;
    float            target_vol;
    float            current_env;
    float            phase;
} SustainVoice;

static bool audio_initialized = false;
static SDL_AudioStream* tone_pool[TONE_POOL_SIZE] = { NULL };
static int tone_next_slot = 0;

static SustainVoice sustain_voices[SUSTAIN_VOICES] = { 0 };

static bool ensure_audio_init(void) {
    if (audio_initialized) return true;
    if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) {
        fprintf(stderr, "[Sound Error] SDL_InitSubSystem(AUDIO) failed: %s\n", SDL_GetError());
        return false;
    }
    audio_initialized = true;
    return true;
}

static void store_native_sound(ObjInstance* inst, NativeSound* ns) {
    uintptr_t ptr = (uintptr_t)ns;
    inst->fields[0] = make_int((int32_t)(uint32_t)(ptr >> 32));
    inst->fields[1] = make_int((int32_t)(uint32_t)(ptr & 0xFFFFFFFFULL));
}

static NativeSound* get_native_sound(ObjInstance* inst) {
    if (inst == NULL) return NULL;
    uint64_t hi = (uint32_t)as_int(inst->fields[0]);
    uint64_t lo = (uint32_t)as_int(inst->fields[1]);
    return (NativeSound*)(uintptr_t)((hi << 32) | lo);
}

static double extract_num(Value v) {
    if (is_float(v)) return as_float(v);
    if (is_int(v))   return (double)as_int(v);
    return 0.0;
}

static float note_to_freq(int32_t note, int32_t octave) {
    int32_t midi = (octave + 1) * 12 + note;
    return 440.0f * powf(2.0f, (float)(midi - 69) / 12.0f);
}

// =========================================================================
// WAV ファイル再生
// =========================================================================

static bool native_sound_init(VM* vm, uint8_t argc) {
    (void)argc;
    ObjString* path   = (ObjString*)as_obj(pop(vm));
    ObjInstance* self = (ObjInstance*)as_obj(pop(vm));

    if (!ensure_audio_init()) {
        push(vm, make_nil());
        return false;
    }

    SDL_AudioSpec spec;
    Uint8* wav_data = NULL;
    Uint32 wav_len  = 0;

    if (!SDL_LoadWAV(string_chars(path), &spec, &wav_data, &wav_len)) {
        fprintf(stderr, "[Sound Error] SDL_LoadWAV('%s') failed: %s\n",
                string_chars(path), SDL_GetError());
        push(vm, make_nil());
        return false;
    }

    SDL_AudioStream* stream = SDL_OpenAudioDeviceStream(
        SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, NULL, NULL
    );
    if (!stream) {
        fprintf(stderr, "[Sound Error] SDL_OpenAudioDeviceStream failed: %s\n", SDL_GetError());
        SDL_free(wav_data);
        push(vm, make_nil());
        return false;
    }

    NativeSound* ns = (NativeSound*)calloc(1, sizeof(NativeSound));
    ns->stream   = stream;
    ns->wav_data = wav_data;
    ns->wav_len  = wav_len;

    store_native_sound(self, ns);
    push(vm, make_obj((Obj*)self));
    return true;
}

static bool native_sound_play(VM* vm, uint8_t argc) {
    (void)argc;
    ObjInstance* self = (ObjInstance*)as_obj(pop(vm));
    NativeSound* ns   = get_native_sound(self);

    if (ns && ns->stream && ns->wav_data) {
        SDL_ClearAudioStream(ns->stream);
        SDL_PutAudioStreamData(ns->stream, ns->wav_data, (int)ns->wav_len);
        SDL_ResumeAudioStreamDevice(ns->stream);
    }

    push(vm, make_nil());
    return true;
}

static bool native_sound_stop(VM* vm, uint8_t argc) {
    (void)argc;
    ObjInstance* self = (ObjInstance*)as_obj(pop(vm));
    NativeSound* ns   = get_native_sound(self);

    if (ns && ns->stream) {
        SDL_PauseAudioStreamDevice(ns->stream);
        SDL_ClearAudioStream(ns->stream);
    }

    push(vm, make_nil());
    return true;
}

static bool native_sound_set_volume(VM* vm, uint8_t argc) {
    (void)argc;
    float vol         = (float)extract_num(pop(vm));
    ObjInstance* self = (ObjInstance*)as_obj(pop(vm));
    NativeSound* ns   = get_native_sound(self);

    if (ns && ns->stream) {
        if (vol < 0.0f) vol = 0.0f;
        SDL_SetAudioStreamGain(ns->stream, vol);
    }

    push(vm, make_nil());
    return true;
}

static bool native_sound_is_playing(VM* vm, uint8_t argc) {
    (void)argc;
    ObjInstance* self = (ObjInstance*)as_obj(pop(vm));
    NativeSound* ns   = get_native_sound(self);

    bool playing = false;
    if (ns && ns->stream) {
        playing = (SDL_GetAudioStreamQueued(ns->stream) > 0);
    }

    push(vm, make_bool(playing));
    return true;
}

static bool native_sound_close(VM* vm, uint8_t argc) {
    (void)argc;
    ObjInstance* self = (ObjInstance*)as_obj(pop(vm));
    NativeSound* ns   = get_native_sound(self);

    if (ns) {
        if (ns->stream)   SDL_DestroyAudioStream(ns->stream);
        if (ns->wav_data) SDL_free(ns->wav_data);
        free(ns);
        store_native_sound(self, NULL);
    }

    push(vm, make_nil());
    return true;
}

// =========================================================================
// ワンショット音生成 (tone / note)
// =========================================================================

static void play_tone_internal(float freq, float duration, float volume) {
    if (duration <= 0.0f || freq <= 0.0f || !ensure_audio_init()) {
        return;
    }
    if (volume < 0.0f) volume = 0.0f;
    if (volume > 1.0f) volume = 1.0f;

    int total_samples = (int)((float)SAMPLE_RATE * duration);
    if (total_samples <= 0) {
        return;
    }

    int slot = -1;
    for (int i = 0; i < TONE_POOL_SIZE; i++) {
        if (tone_pool[i] == NULL || SDL_GetAudioStreamQueued(tone_pool[i]) == 0) {
            slot = i;
            break;
        }
    }
    if (slot == -1) {
        slot = tone_next_slot;
        tone_next_slot = (tone_next_slot + 1) % TONE_POOL_SIZE;
    }

    if (tone_pool[slot] == NULL) {
        SDL_AudioSpec spec = { SDL_AUDIO_F32, 1, SAMPLE_RATE };
        tone_pool[slot] = SDL_OpenAudioDeviceStream(
            SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, NULL, NULL
        );
        if (!tone_pool[slot]) {
            return;
        }
    }

    float* buf = (float*)malloc(sizeof(float) * (size_t)total_samples);
    if (buf) {
        int fade_samples = SAMPLE_RATE / 100;
        if (fade_samples > total_samples / 2) fade_samples = total_samples / 2;

        for (int i = 0; i < total_samples; i++) {
            float t = (float)i / (float)SAMPLE_RATE;
            float wave = 0.75f * sinf(2.0f * PI_F * freq * t)
                       + 0.25f * sinf(4.0f * PI_F * freq * t);

            float env = 1.0f;
            if (i < fade_samples) {
                env = (float)i / (float)fade_samples;
            } else if (i > total_samples - fade_samples) {
                env = (float)(total_samples - i) / (float)fade_samples;
            }
            buf[i] = wave * volume * env;
        }

        SDL_ClearAudioStream(tone_pool[slot]);
        SDL_PutAudioStreamData(tone_pool[slot], buf, total_samples * (int)sizeof(float));
        SDL_ResumeAudioStreamDevice(tone_pool[slot]);
        free(buf);
    }
}

static bool native_sound_tone(VM* vm, uint8_t argc) {
    (void)argc;
    float volume   = (float)extract_num(pop(vm));
    float duration = (float)extract_num(pop(vm));
    float freq     = (float)extract_num(pop(vm));
    pop(vm);

    play_tone_internal(freq, duration, volume);
    push(vm, make_nil());
    return true;
}

static bool native_sound_note(VM* vm, uint8_t argc) {
    (void)argc;
    float   volume   = (float)extract_num(pop(vm));
    int32_t octave   = as_int(pop(vm));
    float   duration = (float)extract_num(pop(vm));
    int32_t note     = as_int(pop(vm));
    pop(vm);

    play_tone_internal(note_to_freq(note, octave), duration, volume);
    push(vm, make_nil());
    return true;
}

// =========================================================================
// 持続音生成 (toneOn / noteOn / noteOff)
// =========================================================================

static void SDLCALL sustain_audio_callback(void* userdata, SDL_AudioStream* stream,
                                           int additional_amount, int total_amount) {
    (void)total_amount;
    SustainVoice* v = (SustainVoice*)userdata;
    if (!v || additional_amount <= 0) return;

    int remaining = additional_amount / (int)sizeof(float);
    float buf[512];

    const float attack_step  = 1.0f / (SAMPLE_RATE * 0.010f); // 10ms アタック
    const float release_step = 1.0f / (SAMPLE_RATE * 0.015f); // 15ms リリース

    while (remaining > 0) {
        int chunk = (remaining > 512) ? 512 : remaining;

        if (!v->active) {
            for (int i = 0; i < chunk; i++) buf[i] = 0.0f;
        } else {
            float phase_step = (2.0f * PI_F * v->freq) / (float)SAMPLE_RATE;
            for (int i = 0; i < chunk; i++) {
                if (v->releasing) {
                    v->current_env -= release_step;
                    if (v->current_env <= 0.0f) {
                        v->current_env = 0.0f;
                        v->active = false;
                        v->releasing = false;
                    }
                } else if (v->current_env < 1.0f) {
                    v->current_env += attack_step;
                    if (v->current_env > 1.0f) v->current_env = 1.0f;
                }

                float wave = 0.75f * sinf(v->phase) + 0.25f * sinf(2.0f * v->phase);
                buf[i] = wave * v->target_vol * v->current_env;

                v->phase += phase_step;
                if (v->phase >= 2.0f * PI_F) v->phase -= 2.0f * PI_F;
            }
        }

        SDL_PutAudioStreamData(stream, buf, chunk * (int)sizeof(float));
        remaining -= chunk;
    }
}

static int32_t start_sustain_internal(float freq, float volume) {
    if (freq <= 0.0f || !ensure_audio_init()) return -1;
    if (volume < 0.0f) volume = 0.0f;
    if (volume > 1.0f) volume = 1.0f;

    int slot = -1;
    for (int i = 0; i < SUSTAIN_VOICES; i++) {
        if (!sustain_voices[i].active) {
            slot = i;
            break;
        }
    }
    if (slot == -1) slot = 0;

    SustainVoice* v = &sustain_voices[slot];
    if (v->stream == NULL) {
        SDL_AudioSpec spec = { SDL_AUDIO_F32, 1, SAMPLE_RATE };
        v->stream = SDL_OpenAudioDeviceStream(
            SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, sustain_audio_callback, v
        );
        if (!v->stream) return -1;
    }

    SDL_LockAudioStream(v->stream);
    v->freq        = freq;
    v->target_vol  = volume;
    v->current_env = 0.0f;
    v->phase       = 0.0f;
    v->releasing   = false;
    v->active      = true;
    SDL_UnlockAudioStream(v->stream);

    SDL_ResumeAudioStreamDevice(v->stream);
    return (int32_t)slot;
}

static bool native_sound_tone_on(VM* vm, uint8_t argc) {
    (void)argc;
    float volume = (float)extract_num(pop(vm));
    float freq   = (float)extract_num(pop(vm));
    pop(vm);

    int32_t id = start_sustain_internal(freq, volume);
    push(vm, make_int(id));
    return true;
}

static bool native_sound_note_on(VM* vm, uint8_t argc) {
    (void)argc;
    float   volume = (float)extract_num(pop(vm));
    int32_t octave = as_int(pop(vm));
    int32_t note   = as_int(pop(vm));
    pop(vm);

    int32_t id = start_sustain_internal(note_to_freq(note, octave), volume);
    push(vm, make_int(id));
    return true;
}

static bool native_sound_note_off(VM* vm, uint8_t argc) {
    (void)argc;
    int32_t id = as_int(pop(vm));
    pop(vm);

    if (id >= 0 && id < SUSTAIN_VOICES && sustain_voices[id].stream != NULL) {
        SDL_LockAudioStream(sustain_voices[id].stream);
        if (sustain_voices[id].active) {
            sustain_voices[id].releasing = true;
        }
        SDL_UnlockAudioStream(sustain_voices[id].stream);
    }

    push(vm, make_nil());
    return true;
}

void register_sound_natives(ObjClass* klass) {
    vm_define_native(klass, "init",      native_sound_init);
    vm_define_native(klass, "play",      native_sound_play);
    vm_define_native(klass, "stop",      native_sound_stop);
    vm_define_native(klass, "setVolume", native_sound_set_volume);
    vm_define_native(klass, "isPlaying", native_sound_is_playing);
    vm_define_native(klass, "close",     native_sound_close);
    vm_define_static_native(klass, "tone",    native_sound_tone);
    vm_define_static_native(klass, "note",    native_sound_note);
    vm_define_static_native(klass, "toneOn",  native_sound_tone_on);
    vm_define_static_native(klass, "noteOn",  native_sound_note_on);
    vm_define_static_native(klass, "noteOff", native_sound_note_off);
}
