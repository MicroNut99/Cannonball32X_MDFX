/* pwm_sound.hpp - V18: the arcade's sound program (OSound + a SegaPCM mixer) on the slave, out of the 32X PWM */
#pragma once
#include <stdint.h>
#define MARS_CMD_SND_START  0x534E          /* master -> slave: start the sound (the slave answers COMM4 = 0) */
extern "C" void pwm_sound_irq();            /* slave: sec_dma1_handler */
void pwm_sound_slave_start();               /* slave */
void pwm_sound_setup(const uint8_t* rom, uint32_t len);     /* master, before MARS_CMD_SND_START */
void pwm_sound_command(uint8_t cmd);        /* master: a game sound command (not the music's) */
void pwm_sound_engine(const uint8_t* data); /* master: OSoundInt::engine_data, every frame */
void pwm_sound_mute(bool on);               /* master */
extern int32_t pwm_peak, pwm_blocks;        /* slave's (read them cache-through) */
#ifndef __32X__
int pwm_host_block(int16_t* out);           /* the PC: one OSound tick, 128 samples at 16 kHz; returns the peak */
#endif
