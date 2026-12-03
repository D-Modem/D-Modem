// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 D-Modem Authors

package main

import (
	"encoding/binary"
	"errors"
	"fmt"
	"os"
)

// readWAV reads a PCM WAV file of 16-bit samples. It returns the samples
// of the first channel and the sample rate.
func readWAV(path string) ([]int16, int, error) {
	b, err := os.ReadFile(path)
	if err != nil {
		return nil, 0, err
	}
	if len(b) < 12 || string(b[0:4]) != "RIFF" || string(b[8:12]) != "WAVE" {
		return nil, 0, errors.New(path + ": not a WAV file")
	}
	var rate, channels, bits int
	for p := 12; p+8 <= len(b); {
		id := string(b[p : p+4])
		size := int(binary.LittleEndian.Uint32(b[p+4 : p+8]))
		body := b[p+8:]
		if size > len(body) {
			size = len(body)
		}
		switch id {
		case "fmt ":
			if size < 16 {
				return nil, 0, errors.New(path + ": short fmt chunk")
			}
			if binary.LittleEndian.Uint16(body[0:2]) != 1 {
				return nil, 0, errors.New(path + ": not PCM")
			}
			channels = int(binary.LittleEndian.Uint16(body[2:4]))
			rate = int(binary.LittleEndian.Uint32(body[4:8]))
			bits = int(binary.LittleEndian.Uint16(body[14:16]))
		case "data":
			if bits != 16 || channels < 1 || rate <= 0 {
				return nil, 0, fmt.Errorf("%s: %d bits, %d channels",
					path, bits, channels)
			}
			step := 2 * channels
			pcm := make([]int16, 0, size/step)
			for i := 0; i+step <= size; i += step {
				pcm = append(pcm, int16(binary.LittleEndian.Uint16(
					body[i:i+2])))
			}
			return pcm, rate, nil
		}
		p += 8 + size + size%2
	}
	return nil, 0, errors.New(path + ": no data chunk")
}

// resample changes pcm from rate from to rate to. Each output sample is
// the mean of the input samples in its interval (a box filter, enough
// for speech), or a linear interpolation when the rate goes up.
func resample(pcm []int16, from, to int) []int16 {
	if from == to || len(pcm) == 0 {
		return pcm
	}
	n := int(int64(len(pcm)) * int64(to) / int64(from))
	out := make([]int16, n)
	ratio := float64(from) / float64(to)
	for i := range out {
		start := float64(i) * ratio
		if ratio <= 1 {
			j := int(start)
			f := start - float64(j)
			a := float64(pcm[j])
			b := a
			if j+1 < len(pcm) {
				b = float64(pcm[j+1])
			}
			out[i] = int16(a + (b-a)*f)
			continue
		}
		j0, j1 := int(start), int(start+ratio)
		if j1 > len(pcm) {
			j1 = len(pcm)
		}
		var sum float64
		for j := j0; j < j1; j++ {
			sum += float64(pcm[j])
		}
		if j1 > j0 {
			out[i] = int16(sum / float64(j1-j0))
		}
	}
	return out
}

// writeWAV writes pcm as a mono 16-bit PCM WAV file at rate.
func writeWAV(path string, pcm []int16, rate int) error {
	data := make([]byte, 44+2*len(pcm))
	copy(data[0:], "RIFF")
	binary.LittleEndian.PutUint32(data[4:], uint32(36+2*len(pcm)))
	copy(data[8:], "WAVEfmt ")
	binary.LittleEndian.PutUint32(data[16:], 16)
	binary.LittleEndian.PutUint16(data[20:], 1)
	binary.LittleEndian.PutUint16(data[22:], 1)
	binary.LittleEndian.PutUint32(data[24:], uint32(rate))
	binary.LittleEndian.PutUint32(data[28:], uint32(rate*2))
	binary.LittleEndian.PutUint16(data[32:], 2)
	binary.LittleEndian.PutUint16(data[34:], 16)
	copy(data[36:], "data")
	binary.LittleEndian.PutUint32(data[40:], uint32(2*len(pcm)))
	for i, v := range pcm {
		binary.LittleEndian.PutUint16(data[44+2*i:], uint16(v))
	}
	return os.WriteFile(path, data, 0o644)
}

// ResampleWAV reads the WAV file in, and writes it to out as mono 16-bit
// PCM at rate (Asterisk plays a .wav file at 8000 Hz).
func ResampleWAV(in, out string, rate int) error {
	pcm, r, err := readWAV(in)
	if err != nil {
		return err
	}
	return writeWAV(out, resample(pcm, r, rate), rate)
}
