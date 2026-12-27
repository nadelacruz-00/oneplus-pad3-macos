<!-- SPDX-License-Identifier: BSD-2-Clause-Patent -->

SM8750 DisplayPort over USB-C: run on the thread of the port's owner, Sm8750UsbHost (`Sm8750UsbcPort.h`): the display half of the QMP PHY, AUX, EDID, link training and the video stream. The PHY's common part and its USB 3 half are the port owner's (`ComboPhy.h`). `DpOutput.h` orders the steps and `DpSource.h` writes the registers; Sm8750Dpu scans out (`Sm8750DpuOutput.h`) and NativeGopDisplay hands the display to macOS (`Sm8750DpClient.h`).

Boot argument `sm8750-dp`: 0 does nothing (default); 1 follows the plug; 2 and 3 need no display and send 1440p60 and 4K60 on an open link.

Sound: when the EDID says the display plays any, the same thread turns the link's sound on and off as the audio driver asks (`Sm8750DpSoundClient`), always 48 kHz stereo. Before the link stops (another mode, a new training, sleep, an unplug) it waits for the audio driver to stop; once the stream is back, the audio driver asks again. The tests' display plays sound too. The service's property `sm8750-dp-sound` is the state, with the registers read back while it plays.
