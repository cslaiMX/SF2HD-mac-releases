# 編譯方法

需要 Xcode 命令列工具與 CMake 3.21 以上。

```sh
git clone https://github.com/fightcadeorg/fightcade-fbneo upstream/fightcade-fbneo
git -C upstream/fightcade-fbneo checkout b986cb7f2a4910aeee9d3da00ed69474d3e1e3c4
cmake -S . -B build
cmake --build build -j 8 --target SF2HD.app
```

成品在 `build/SF2HD.app`，同時支援 Apple 晶片與 Intel。

- `src/`、`patches/`、`compat/`：Mac 移植的程式與對 FBNeo 的修改
- `upstream/sf2hd-1.0.6/`：SF2HD 原作者對 FBNeo 的修改，照原樣附上
- ROM 與高解析素材不在這裡
