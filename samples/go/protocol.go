package main

import (
	"bytes"
	"encoding/binary"
	"errors"
	"math"
)

const samplesPerFrame = 800

type sampleFrame struct {
	id      uint32
	voltage [samplesPerFrame]float64
	current [samplesPerFrame]float64 // amperes
}

type frameParser struct {
	pending     []byte
	calibration [8]float64
	calibrated  bool
}

func statusQuery() [64]byte {
	var packet [64]byte
	packet[0], packet[1], packet[2], packet[3] = 0x55, 0xaa, 0x40, 0x04
	packet[62], packet[63] = 0x0a, 0x0d
	return packet
}

func (p *frameParser) add(data []byte) error {
	p.pending = append(p.pending, data...)
	if len(p.pending) > 65536 {
		return errors.New("USB frame buffer exceeded limit")
	}
	return nil
}

// next returns one recognized frame. An incomplete or unknown frame is harmless.
func (p *frameParser) next() (byte, *sampleFrame, error) {
	for len(p.pending) >= 4 {
		at := bytes.Index(p.pending, []byte{0xaa, 0x55})
		if at < 0 {
			if p.pending[len(p.pending)-1] == 0xaa {
				p.pending = p.pending[len(p.pending)-1:]
			} else {
				p.pending = p.pending[:0]
			}
			return 0, nil, nil
		}
		p.pending = p.pending[at:]
		if len(p.pending) < 4 {
			return 0, nil, nil
		}
		size := int(binary.LittleEndian.Uint16(p.pending[2:4]))
		if size < 8 || size > 4096 {
			p.pending = p.pending[1:]
			continue
		}
		if len(p.pending) < size {
			return 0, nil, nil
		}
		if p.pending[size-2] != 0x0a || p.pending[size-1] != 0x0d {
			p.pending = p.pending[1:]
			continue
		}
		frame := p.pending[:size]
		if size == 64 && frame[4] == 0x04 && frame[5] == 0x04 {
			for i := range p.calibration {
				p.calibration[i] = float64(math.Float32frombits(binary.LittleEndian.Uint32(frame[6+i*4:])))
				if math.IsNaN(p.calibration[i]) || math.IsInf(p.calibration[i], 0) {
					return 0, nil, errors.New("invalid calibration value")
				}
			}
			for _, i := range []int{0, 2, 4, 6} {
				if p.calibration[i] <= 0 {
					return 0, nil, errors.New("invalid calibration slope")
				}
			}
			p.calibrated = true
			p.pending = p.pending[size:]
			return 4, nil, nil
		}
		if size == 3212 && frame[4] == 0x01 && frame[5] == 0x04 && p.calibrated {
			result := &sampleFrame{id: binary.LittleEndian.Uint32(frame[3206:3210])}
			for i := 0; i < samplesPerFrame; i++ {
				point := frame[6+i*4:]
				rawVoltage := binary.LittleEndian.Uint16(point)
				rawCurrent := binary.LittleEndian.Uint16(point[2:])
				voltage := float64(rawVoltage)*p.calibration[0]*100 + p.calibration[1]
				currentMa := 0.0
				if currentRange := int(rawCurrent >> 14); currentRange != 0 {
					code := rawCurrent & 0x0fff
					currentMa = (float64(code)*p.calibration[currentRange*2]*100 - voltage + p.calibration[currentRange*2+1]) / 1000
				}
				if math.IsNaN(voltage) || math.IsInf(voltage, 0) || math.IsNaN(currentMa) || math.IsInf(currentMa, 0) {
					return 0, nil, errors.New("non-finite sample value")
				}
				result.voltage[i] = voltage
				result.current[i] = currentMa / 1000
			}
			p.pending = p.pending[size:]
			return 1, result, nil
		}
		p.pending = p.pending[size:]
	}
	return 0, nil, nil
}
