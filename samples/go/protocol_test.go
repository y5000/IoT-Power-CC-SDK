package main

import (
	"encoding/binary"
	"math"
	"testing"
)

func TestSplitStatusAndSampleFrame(t *testing.T) {
	var status [64]byte
	status[0], status[1] = 0xaa, 0x55
	binary.LittleEndian.PutUint16(status[2:], 64)
	status[4], status[5] = 0x04, 0x04
	calibration := [8]float32{0.0001, 0, 10, 0, 10, 0, 10, 0}
	for i, c := range calibration {
		binary.LittleEndian.PutUint32(status[6+i*4:], math.Float32bits(c))
	}
	status[62], status[63] = 0x0a, 0x0d
	var samples [3212]byte
	samples[0], samples[1] = 0xaa, 0x55
	binary.LittleEndian.PutUint16(samples[2:], 3212)
	samples[4], samples[5] = 0x01, 0x04
	for i := 0; i < samplesPerFrame; i++ {
		binary.LittleEndian.PutUint16(samples[6+i*4:], 500)
		binary.LittleEndian.PutUint16(samples[8+i*4:], 0x4000|1000)
	}
	binary.LittleEndian.PutUint32(samples[3206:], 42)
	samples[3210], samples[3211] = 0x0a, 0x0d
	var parser frameParser
	if err := parser.add(append([]byte{0x00}, status[:20]...)); err != nil {
		t.Fatal(err)
	}
	if kind, _, err := parser.next(); kind != 0 || err != nil {
		t.Fatalf("incomplete status: %d, %v", kind, err)
	}
	if err := parser.add(append(status[20:], samples[:100]...)); err != nil {
		t.Fatal(err)
	}
	if kind, _, err := parser.next(); kind != 4 || err != nil {
		t.Fatalf("status: %d, %v", kind, err)
	}
	if kind, _, err := parser.next(); kind != 0 || err != nil {
		t.Fatalf("incomplete samples: %d, %v", kind, err)
	}
	if err := parser.add(samples[100:]); err != nil {
		t.Fatal(err)
	}
	kind, frame, err := parser.next()
	if err != nil || kind != 1 || frame.id != 42 {
		t.Fatalf("samples: %d, %v, %v", kind, frame, err)
	}
	if math.Abs(frame.voltage[0]-5) > 0.001 || math.Abs(frame.current[799]-1) > 0.001 {
		t.Fatalf("unexpected readings: %.6f V, %.6f A", frame.voltage[0], frame.current[799])
	}
}

func TestStatusQuery(t *testing.T) {
	packet := statusQuery()
	if packet[0] != 0x55 || packet[1] != 0xaa || packet[2] != 0x40 || packet[3] != 0x04 || packet[62] != 0x0a || packet[63] != 0x0d {
		t.Fatal("invalid 64 byte status query")
	}
}
