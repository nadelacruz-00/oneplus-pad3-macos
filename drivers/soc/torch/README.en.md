<!-- SPDX-License-Identifier: BSD-2-Clause-Patent -->

Four PM8550 sinks in pairs <1 4> and <2 3>. Disabled by default; ON lights both pairs at their rating (500 mA each, 1000 mA total). PMIC thermal/fault protection and write readback remain active. Enable the service with sm8750-torch=2. CLI: on [mA [seconds]], off, toggle, status. No default automatic deadline. Board parameters come from /chosen/erhai-torch.
