## 修复面包板上的误接线

拖动虚电端子、虚电二端口网络或普通元件时，原先可能从下方的面包板孔拉出一根导线。现在，鼠标悬停、按下和接线吸附都会考虑元件的叠放顺序。元件遮住的板孔和下层引脚不会抢走鼠标操作。

从元件自身的引脚仍可正常引线。透过万用表两根表笔引线之间的空隙，也可以连接露出的板孔。已有工程的接线和仿真规则保持不变。

详见[实验台操作指南](https://github.com/LeonhardtHUST/ProtoVirtuo/blob/v1.3.1/docs/BENCH_WORKSPACE.md)。

## 下载与兼容性

下方提供 macOS、Windows x64 和 Linux x86_64 桌面包，均未签名。也可使用[网页编辑器](https://leonhardthust.github.io/ProtoVirtuo/app/)。工程格式和 VEP/1 协议保持不变，仍可打开旧版 .dez 文件。

ProtoVirtuo 采用 GPL-3.0-only。原项目的 MIT 声明和第三方许可见安装包内的 LICENSE、CREDITS.md 和 THIRD_PARTY_NOTICES.md。
