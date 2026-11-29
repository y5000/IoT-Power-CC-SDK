package main

import (
	"encoding/binary"
	"errors"
	"fmt"
	"runtime"
	"strings"
	"syscall"
	"unsafe"
)

var (
	setupAPI = syscall.NewLazyDLL("setupapi.dll")
	winUSB   = syscall.NewLazyDLL("winusb.dll")
	kernel32 = syscall.NewLazyDLL("kernel32.dll")

	setupGetClassDevs   = setupAPI.NewProc("SetupDiGetClassDevsW")
	setupEnumInterfaces = setupAPI.NewProc("SetupDiEnumDeviceInterfaces")
	setupGetDetail      = setupAPI.NewProc("SetupDiGetDeviceInterfaceDetailW")
	setupDestroy        = setupAPI.NewProc("SetupDiDestroyDeviceInfoList")
	usbInitialize       = winUSB.NewProc("WinUsb_Initialize")
	usbQuerySettings    = winUSB.NewProc("WinUsb_QueryInterfaceSettings")
	usbQueryPipe        = winUSB.NewProc("WinUsb_QueryPipe")
	usbSetPolicy        = winUSB.NewProc("WinUsb_SetPipePolicy")
	usbRead             = winUSB.NewProc("WinUsb_ReadPipe")
	usbWrite            = winUSB.NewProc("WinUsb_WritePipe")
	usbGetResult        = winUSB.NewProc("WinUsb_GetOverlappedResult")
	usbAbortPipe        = winUSB.NewProc("WinUsb_AbortPipe")
	usbFree             = winUSB.NewProc("WinUsb_Free")
	createEvent         = kernel32.NewProc("CreateEventW")
	waitSingle          = kernel32.NewProc("WaitForSingleObject")
	cancelIO            = kernel32.NewProc("CancelIoEx")
)

type guid struct {
	data1 uint32
	data2 uint16
	data3 uint16
	data4 [8]byte
}

var usbDeviceGUID = guid{0xa5dcbf10, 0x6530, 0x11d2, [8]byte{0x90, 0x1f, 0x00, 0xc0, 0x4f, 0xb9, 0x51, 0xed}}

type interfaceData struct {
	size     uint32
	guid     guid
	flags    uint32
	reserved uintptr
}

type pipeInfo struct {
	pipeType  uint32
	pipeID    byte
	_         byte
	maxPacket uint16
	interval  byte
	_         [3]byte
}

type usbDevice struct {
	file            syscall.Handle
	interfaceHandle uintptr
	in, out         byte
	parser          frameParser
}

func winErr(operation string, err error) error {
	return fmt.Errorf("%s: %w", operation, err)
}

func deviceID(path string) string {
	lower := strings.ToLower(path)
	if !strings.Contains(lower, "vid_1209") || !strings.Contains(lower, "pid_7301") {
		return ""
	}
	parts := strings.Split(path, "#")
	if len(parts) < 4 {
		return ""
	}
	return strings.ToUpper(parts[2])
}

func devicePaths() ([]string, error) {
	if unsafe.Sizeof(uintptr(0)) != 8 {
		return nil, errors.New("this WinUSB sample requires Windows x64")
	}
	const flags = 0x02 | 0x10 // DIGCF_PRESENT | DIGCF_DEVICEINTERFACE
	set, _, err := setupGetClassDevs.Call(uintptr(unsafe.Pointer(&usbDeviceGUID)), 0, 0, flags)
	if set == ^uintptr(0) {
		return nil, winErr("SetupDiGetClassDevsW", err)
	}
	defer setupDestroy.Call(set)
	var paths []string
	for index := uint32(0); ; index++ {
		item := interfaceData{size: uint32(unsafe.Sizeof(interfaceData{}))}
		ok, _, enumErr := setupEnumInterfaces.Call(set, 0, uintptr(unsafe.Pointer(&usbDeviceGUID)), uintptr(index), uintptr(unsafe.Pointer(&item)))
		if ok == 0 {
			if enumErr == syscall.Errno(259) { // ERROR_NO_MORE_ITEMS
				break
			}
			return nil, winErr("SetupDiEnumDeviceInterfaces", enumErr)
		}
		var needed uint32
		setupGetDetail.Call(set, uintptr(unsafe.Pointer(&item)), 0, 0, uintptr(unsafe.Pointer(&needed)), 0)
		if needed < 10 || needed > 65536 {
			return nil, errors.New("invalid device interface path length")
		}
		storage := make([]byte, needed)
		binary.LittleEndian.PutUint32(storage[:4], 8) // SP_DEVICE_INTERFACE_DETAIL_DATA_W.cbSize on x64
		ok, _, detailErr := setupGetDetail.Call(set, uintptr(unsafe.Pointer(&item)), uintptr(unsafe.Pointer(&storage[0])), uintptr(needed), 0, 0)
		if ok == 0 {
			return nil, winErr("SetupDiGetDeviceInterfaceDetailW", detailErr)
		}
		path := make([]uint16, 0, len(storage)/2)
		for offset := 4; offset+1 < len(storage); offset += 2 {
			ch := binary.LittleEndian.Uint16(storage[offset:])
			if ch == 0 {
				break
			}
			path = append(path, ch)
		}
		name := syscall.UTF16ToString(path)
		if deviceID(name) != "" {
			paths = append(paths, name)
		}
	}
	return paths, nil
}

func devices() ([]string, error) {
	paths, err := devicePaths()
	if err != nil {
		return nil, err
	}
	seen := map[string]bool{}
	ids := make([]string, 0, len(paths))
	for _, path := range paths {
		id := deviceID(path)
		if !seen[id] {
			ids = append(ids, id)
			seen[id] = true
		}
	}
	return ids, nil
}

func openDevice(id string) (device *usbDevice, err error) {
	paths, err := devicePaths()
	if err != nil {
		return nil, err
	}
	var selected string
	for _, path := range paths {
		if deviceID(path) == strings.ToUpper(id) {
			selected = path
			break
		}
	}
	if selected == "" {
		return nil, errors.New("USB device not found")
	}
	device = &usbDevice{file: syscall.InvalidHandle}
	defer func(d *usbDevice) {
		if err != nil {
			d.close()
		}
	}(device)
	name, err := syscall.UTF16PtrFromString(selected)
	if err != nil {
		return nil, err
	}
	device.file, err = syscall.CreateFile(name, syscall.GENERIC_READ|syscall.GENERIC_WRITE,
		syscall.FILE_SHARE_READ|syscall.FILE_SHARE_WRITE, nil, syscall.OPEN_EXISTING, syscall.FILE_FLAG_OVERLAPPED, 0)
	if err != nil {
		return nil, winErr("CreateFile", err)
	}
	if ok, _, callErr := usbInitialize.Call(uintptr(device.file), uintptr(unsafe.Pointer(&device.interfaceHandle))); ok == 0 {
		return nil, winErr("WinUsb_Initialize", callErr)
	}
	var descriptor [9]byte
	if ok, _, callErr := usbQuerySettings.Call(device.interfaceHandle, 0, uintptr(unsafe.Pointer(&descriptor[0]))); ok == 0 {
		return nil, winErr("WinUsb_QueryInterfaceSettings", callErr)
	}
	for index := byte(0); index < descriptor[4]; index++ {
		var pipe pipeInfo
		if ok, _, callErr := usbQueryPipe.Call(device.interfaceHandle, 0, uintptr(index), uintptr(unsafe.Pointer(&pipe))); ok == 0 {
			return nil, winErr("WinUsb_QueryPipe", callErr)
		}
		if pipe.pipeType == 2 { // UsbdPipeTypeBulk
			if pipe.pipeID&0x80 != 0 {
				device.in = pipe.pipeID
			} else {
				device.out = pipe.pipeID
			}
		}
	}
	if device.in == 0 || device.out == 0 {
		return nil, errors.New("Bulk IN/OUT endpoint missing")
	}
	timeout := uint32(500)
	if ok, _, callErr := usbSetPolicy.Call(device.interfaceHandle, uintptr(device.in), 0x03, 4, uintptr(unsafe.Pointer(&timeout))); ok == 0 {
		return nil, winErr("WinUsb_SetPipePolicy", callErr)
	}
	query := statusQuery()
	if err := device.transfer(false, query[:]); err != nil {
		return nil, err
	}
	return device, nil
}

func (d *usbDevice) close() {
	if d.interfaceHandle != 0 {
		usbFree.Call(d.interfaceHandle)
		d.interfaceHandle = 0
	}
	if d.file != syscall.InvalidHandle {
		syscall.CloseHandle(d.file)
		d.file = syscall.InvalidHandle
	}
}

func (d *usbDevice) queryPps() error {
	query := ppsQuery()
	return d.transfer(false, query[:])
}

func (d *usbDevice) queryStatus() error {
	query := statusQuery()
	return d.transfer(false, query[:])
}

func (d *usbDevice) setPps(voltage, current uint16) error {
	command := setPacket(voltage, current, true)
	return d.transfer(false, command[:])
}

func (d *usbDevice) setPd(on bool) error {
	command := setPacket(3300, 2000, on)
	return d.transfer(false, command[:])
}

var errReadTimeout = errors.New("USB read timeout")

func (d *usbDevice) transfer(read bool, buffer []byte) error {
	defer runtime.KeepAlive(buffer)
	event, _, eventErr := createEvent.Call(0, 1, 0, 0)
	if event == 0 {
		return winErr("CreateEventW", eventErr)
	}
	defer syscall.CloseHandle(syscall.Handle(event))
	overlap := syscall.Overlapped{HEvent: syscall.Handle(event)}
	defer runtime.KeepAlive(&overlap)
	var count uint32
	pipe := d.out
	proc := usbWrite
	if read {
		pipe, proc = d.in, usbRead
	}
	ok, _, callErr := proc.Call(d.interfaceHandle, uintptr(pipe), uintptr(unsafe.Pointer(&buffer[0])), uintptr(len(buffer)), uintptr(unsafe.Pointer(&count)), uintptr(unsafe.Pointer(&overlap)))
	if ok == 0 && callErr == syscall.Errno(997) { // ERROR_IO_PENDING
		result, _, _ := waitSingle.Call(event, 1000)
		if result == 0 { // WAIT_OBJECT_0
			ok, _, callErr = usbGetResult.Call(d.interfaceHandle, uintptr(unsafe.Pointer(&overlap)), uintptr(unsafe.Pointer(&count)), 0)
		} else {
			if read {
				usbAbortPipe.Call(d.interfaceHandle, uintptr(pipe))
			}
			cancelIO.Call(uintptr(d.file), uintptr(unsafe.Pointer(&overlap)))
			usbGetResult.Call(d.interfaceHandle, uintptr(unsafe.Pointer(&overlap)), uintptr(unsafe.Pointer(&count)), 1)
			if read && result == 258 {
				return errReadTimeout
			} // WAIT_TIMEOUT
			return errors.New("USB transfer wait failed")
		}
	}
	if ok == 0 {
		if read && (callErr == syscall.Errno(121) || callErr == syscall.Errno(1460)) {
			return errReadTimeout
		}
		return winErr("WinUSB transfer", callErr)
	}
	if !read && int(count) != len(buffer) {
		return errors.New("short USB command write")
	}
	if read {
		if count > uint32(len(buffer)) {
			return errors.New("USB transfer exceeded buffer")
		}
		return d.parser.add(buffer[:count])
	}
	return nil
}

func (d *usbDevice) readNext() (byte, *sampleFrame, error) {
	for reads := 0; reads < 8; reads++ {
		kind, frame, err := d.parser.next()
		if kind != 0 || err != nil {
			return kind, frame, err
		}
		var buffer [4096]byte
		err = d.transfer(true, buffer[:])
		if err == errReadTimeout {
			return 0, nil, nil
		}
		if err != nil {
			return 0, nil, err
		}
	}
	return 0, nil, nil
}
