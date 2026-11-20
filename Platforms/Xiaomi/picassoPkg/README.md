# Picasso platform diagnostics

## Temperature Sensors

Select **Temperature Sensors** in the boot device menu with the volume keys,
then press Power to open it. The page reads the device's TSENS protocol once
per second. Volume Up / Esc returns to the device menu. Power is ignored on
this page so a repeated entry press cannot immediately close it. It does not change
thresholds, enable interrupts, or write sensor registers.

The platform includes the original picasso `TsensDxe.efi` in DXE and APRIORI,
after DAL, HWIO and ChipInfo. The previous failure at `0x0C223004` accessed
controller 1 outside the old mapping. Both controllers must be mapped before
dispatch; the region names must also match `Binaries/picasso/RawFiles/uefiplat.cfg`
because DALSYSDxe looks them up by name:

| Region | Base | Size |
| --- | --- | --- |
| `TSENS0` | `0x0C222000` | `0x1000` |
| `TSENS1` | `0x0C223000` | `0x1000` |
| `TSENS0_TM` | `0x0C263000` | `0x1000` |
| `TSENS1_TM` | `0x0C265000` | `0x1000` |

The separate reset page at `0x0C264000` retains the existing platform mapping.

### Protocol compatibility

`PicassoThermal.c` consumes the ABI of the locked picasso binary from
`BOOT.XF.3.3.1-00049-SAIPANLAZ-1`. Its protocol GUID is
`E8D644E6-47AE-DA4E-9D3C-DAB82430EBF8`, and its revision is `0x20001`.
The protocol table at RVA `0x6098` contains a 64-bit revision followed by
`GetNumSensors(UINT32 *)`, `GetTemp(UINT32, INT32 *)`, and `GetMaxTemp(INT32 *)`.
There is no `This` argument. The page checks the revision before calling it.

The binary reads the signed temperature code from TM status at
`base + 0xA0 + 4 * sensor`. Each unit is 0.1 degree Celsius, also confirmed by
the device's Android `tsens2xxx.c` conversion to millidegrees. Sensor numbers
come from the vendor BSP; the page does not guess CPU/GPU labels. A sensor
disabled in the BSP can report `Unsupported`; failure to publish the protocol
or read any sensors is a failed diagnostic.

### Hardware acceptance

1. Reach the boot device menu without a Data Abort, hang, or unexpected reset.
2. Open Temperature Sensors: protocol revision and a nonzero sensor count
   appear, and enabled sensors produce plausible Celsius readings.
3. Observe several refreshes, return with Volume Up, and reopen the page.
4. Verify Mass Storage still opens and exits, and repeat a reboot/cold boot.

A successful build confirms inclusion and ABI checks only. Hardware readings
and stability require a device result for that specific image.
