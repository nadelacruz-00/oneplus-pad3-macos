<!-- SPDX-License-Identifier: BSD-2-Clause-Patent -->

PM8550 四路手电：两组通道 `<1 4>`、`<2 3>`，默认关闭；开启默认用满两组额定电流（每组 500 mA，共 1000 mA）。保留 PMIC 温控、故障关断和每次写后读回。`sm8750-torch=2` 启用控制服务，CLI 支持 `on [mA [seconds]]`、`off`、`toggle`、`status`。默认无自动关灯计时。板级参数由 `/chosen/erhai-torch` 提供。
