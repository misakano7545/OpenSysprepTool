// 本文件由 tools/gen_tmffun.py 生成，不要手改。
// 坐标来自 docs/sc_layout/TMFFUN.json（DFM 逐字），
// 绑定与文案来自 tools/ui_bindings/tmffun.json。

namespace {

const ControlSpec kControlsSheet1[] = {
    {"Gb_DM1_Fontset", "group", "字体颜色设置", 7, 3, 725, 62, "", "", "", "", "", nullptr, 0, nullptr},
    {"Lab_DM1_FontColor", "label", "文字常态颜色:", 3, 18, 94, 21, "", "", "", "", "", nullptr, 0, "Gb_DM1_Fontset"},
    {"Ed_DM1_FontColor", "edit", "", 159, 11, 114, 26, "deploy.style.grid.fontColor", "", "", "", "", nullptr, 0, "Gb_DM1_Fontset"},
    {"Btn_DM1_FontColorSet", "button", "取色(&C)", 279, 10, 75, 27, "deploy.style.grid.fontColor", "", "", "", "color", nullptr, 0, "Gb_DM1_Fontset"},
    {"Btn_DM1_FontHotColorSet", "button", "取色(&D)", 647, 10, 75, 27, "deploy.style.grid.fontHotColor", "", "", "", "color", nullptr, 0, "Gb_DM1_Fontset"},
    {"Ed_DM1_FontHotColor", "edit", "", 527, 11, 114, 26, "deploy.style.grid.fontHotColor", "", "", "", "", nullptr, 0, "Gb_DM1_Fontset"},
    {"Lab_DM1_FontHotColor", "label", "文字高亮颜色:", 360, 18, 105, 21, "", "", "", "", "", nullptr, 0, "Gb_DM1_Fontset"},
    {"Gb_DM1_Probarset", "group", "进度条颜色设置", 7, 71, 725, 74, "", "", "", "", "", nullptr, 0, nullptr},
    {"Lab_DM1_ProBarColor", "label", "进度条底部颜色:", 3, 18, 94, 21, "", "", "", "", "", nullptr, 0, "Gb_DM1_Probarset"},
    {"Ed_DM1_ProBarColor", "edit", "", 159, 11, 114, 26, "deploy.style.grid.barColor", "", "", "", "", nullptr, 0, "Gb_DM1_Probarset"},
    {"Btn_DM1_ProBarColor", "button", "取色(&C)", 279, 10, 75, 27, "deploy.style.grid.barColor", "", "", "", "color", nullptr, 0, "Gb_DM1_Probarset"},
    {"Btn_DM1_ProBarHotColor", "button", "取色(&D)", 647, 10, 75, 27, "deploy.style.grid.barHotColor", "", "", "", "color", nullptr, 0, "Gb_DM1_Probarset"},
    {"Ed_DM1_ProBarHotColor", "edit", "", 527, 11, 114, 26, "deploy.style.grid.barHotColor", "", "", "", "", nullptr, 0, "Gb_DM1_Probarset"},
    {"Lab_DM1_ProBarHotColor", "label", "进度条高亮颜色:", 360, 18, 105, 21, "", "", "", "", "", nullptr, 0, "Gb_DM1_Probarset"},
    {"Gb_DM1_Textset", "group", "文字设置", 7, 151, 725, 146, "", "", "", "", "", nullptr, 0, nullptr},
    {"Text1_DM1_Tilte", "label", "部署前标题:", 3, 10, 94, 21, "", "", "", "", "", nullptr, 0, "Gb_DM1_Textset"},
    {"Text1Ed_DM1_Tilte", "edit", "", 103, 3, 251, 26, "deploy.style.grid.title0", "", "", "", "", nullptr, 0, "Gb_DM1_Textset"},
    {"Text1_DM1_Text", "label", "部署前内容:", 371, 10, 94, 21, "", "", "", "", "", nullptr, 0, "Gb_DM1_Textset"},
    {"Text1Ed_DM1_Text", "edit", "", 471, 3, 251, 26, "deploy.style.grid.text0", "", "", "", "", nullptr, 0, "Gb_DM1_Textset"},
    {"Text2_DM1_Tilte", "label", "部署中标题:", 3, 42, 94, 21, "", "", "", "", "", nullptr, 0, "Gb_DM1_Textset"},
    {"Text2Ed_DM1_Tilte", "edit", "", 103, 35, 251, 26, "deploy.style.grid.title1", "", "", "", "", nullptr, 0, "Gb_DM1_Textset"},
    {"Text2_DM1_Text", "label", "部署中内容:", 371, 42, 94, 21, "", "", "", "", "", nullptr, 0, "Gb_DM1_Textset"},
    {"Text2Ed_DM1_Text", "edit", "", 471, 35, 251, 26, "deploy.style.grid.text1", "", "", "", "", nullptr, 0, "Gb_DM1_Textset"},
    {"Text3_DM1_Tilte", "label", "注册组件标题:", 3, 74, 94, 21, "", "", "", "", "", nullptr, 0, "Gb_DM1_Textset"},
    {"Text3Ed_DM1_Tilte", "edit", "", 103, 67, 251, 26, "deploy.style.grid.title2", "", "", "", "", nullptr, 0, "Gb_DM1_Textset"},
    {"Text3_DM1_Text", "label", "注册组件内容:", 371, 74, 94, 21, "", "", "", "", "", nullptr, 0, "Gb_DM1_Textset"},
    {"Text3Ed_DM1_Text", "edit", "", 471, 67, 251, 26, "deploy.style.grid.text2", "", "", "", "", nullptr, 0, "Gb_DM1_Textset"},
    {"Text4_DM1_Tilte", "label", "部署后标题:", 3, 106, 94, 21, "", "", "", "", "", nullptr, 0, "Gb_DM1_Textset"},
    {"Text4Ed_DM1_Tilte", "edit", "", 103, 99, 251, 26, "deploy.style.grid.title3", "", "", "", "", nullptr, 0, "Gb_DM1_Textset"},
    {"Text4_DM1_Text", "label", "部署后内容:", 371, 106, 94, 21, "", "", "", "", "", nullptr, 0, "Gb_DM1_Textset"},
    {"Text4Ed_DM1_Text", "edit", "", 471, 99, 251, 26, "deploy.style.grid.text3", "", "", "", "", nullptr, 0, "Gb_DM1_Textset"},
    {"Btn_DM1_Save", "button", "保存(&S)", 640, 303, 89, 27, "", "", "", "", "save", nullptr, 0, nullptr},
    {"Cb_DM1_Timer", "check", "开启安装计时", 10, 311, 163, 17, "deploy.showInstallTimer", "", "", "", "", nullptr, 0, nullptr},
};
const int kControlCountSheet1 = static_cast<int>(sizeof(kControlsSheet1) / sizeof(kControlsSheet1[0]));

const char* const kItems_Cb_Pbtypes[] = {
    "直角彩色",
    "圆角彩色",
    "自定义样式",
};
const char* const kItems_Cb_Hotkey1key[] = {
    "F1",
    "F2",
    "F3",
    "F4",
    "F5",
    "F6",
    "F7",
    "F8",
    "F9",
    "F10",
    "F11",
    "F12",
};
const char* const kItems_Cb_Hotkey2key[] = {
    "F1",
    "F2",
    "F3",
    "F4",
    "F5",
    "F6",
    "F7",
    "F8",
    "F9",
    "F10",
    "F11",
    "F12",
};
const char* const kItems_Cb_Hotkey3key[] = {
    "F1",
    "F2",
    "F3",
    "F4",
    "F5",
    "F6",
    "F7",
    "F8",
    "F9",
    "F10",
    "F11",
    "F12",
};
const ControlSpec kControlsSheet2[] = {
    {"Gb_DM3_Pbset", "group", "进度条设置", 7, 11, 725, 78, "", "", "", "", "", nullptr, 0, nullptr},
    {"Lab_Pbtype", "label", "进度条样式 :", 3, 10, 76, 21, "", "", "", "", "", nullptr, 0, "Gb_DM3_Pbset"},
    {"Cb_Pbtypes", "combo", "", 85, 3, 108, 26, "deploy.progressBarStyle", "", "", "", "", kItems_Cb_Pbtypes, 3, "Gb_DM3_Pbset"},
    {"Lab_PbtypeDiybg", "label", "背景图:", 199, 10, 74, 21, "", "", "", "", "", nullptr, 0, "Gb_DM3_Pbset"},
    {"Ed_PbtypeDiybg", "edit", "", 279, 3, 105, 26, "deploy.progressBarBgImage", "", "", "", "", nullptr, 0, "Gb_DM3_Pbset"},
    {"Btn_PbtypeDiybg", "button", "浏览(&B)", 390, 3, 75, 27, "deploy.progressBarBgImage", "", "", "", "browse", nullptr, 0, "Gb_DM3_Pbset"},
    {"Lab_PbtypeDiypro", "label", "进度图:", 483, 10, 54, 21, "", "", "", "", "", nullptr, 0, "Gb_DM3_Pbset"},
    {"Ed_PbtypeDiypro", "edit", "", 536, 3, 105, 26, "deploy.progressBarFillImage", "", "", "", "", nullptr, 0, "Gb_DM3_Pbset"},
    {"Btn_PbtypeDiypro", "button", "浏览(&K)", 647, 2, 75, 27, "deploy.progressBarFillImage", "", "", "", "browse", nullptr, 0, "Gb_DM3_Pbset"},
    {"Gb_DM3_Basic", "group", "基本设置", 7, 95, 725, 210, "", "", "", "", "", nullptr, 0, nullptr},
    {"Lab_FontColourSet", "label", "字体颜色设置:", 3, 10, 94, 21, "", "", "", "", "", nullptr, 0, "Gb_DM3_Basic"},
    {"Ed_FontColourSet", "edit", "", 279, 3, 362, 26, "deploy.style.colorBar.fontColor", "", "", "", "", nullptr, 0, "Gb_DM3_Basic"},
    {"Btn_FontColourSet", "button", "取色(&E)", 647, 3, 75, 27, "deploy.style.colorBar.fontColor", "", "", "", "color", nullptr, 0, "Gb_DM3_Basic"},
    {"Cb_Openhotkey", "check", "开启快捷键启动程序功能", 3, 43, 163, 17, "deploy.enableHotkeys", "", "", "", "", nullptr, 0, "Gb_DM3_Basic"},
    {"Gb_Hotkeyinfo", "group", "", 3, 60, 726, 117, "", "", "", "", "", nullptr, 0, "Gb_DM3_Basic"},
    {"Lab_Hotkey1tip", "label", "文字说明:", 13, 195, 69, 21, "", "", "", "", "", nullptr, 0, nullptr},
    {"Ed_Hotkey1tip", "edit", "", 82, 188, 198, 26, "deploy.hotkey.1.tip", "", "", "", "", nullptr, 0, nullptr},
    {"Ed_Hotkey2tip", "edit", "", 82, 222, 198, 26, "deploy.hotkey.2.tip", "", "", "", "", nullptr, 0, nullptr},
    {"Lab_Hotkey2tip", "label", "文字说明:", 13, 229, 69, 21, "", "", "", "", "", nullptr, 0, nullptr},
    {"Lab_Hotkey3tip", "label", "文字说明:", 11, 263, 71, 21, "", "", "", "", "", nullptr, 0, nullptr},
    {"Ed_Hotkey3tip", "edit", "", 82, 256, 196, 26, "deploy.hotkey.3.tip", "", "", "", "", nullptr, 0, nullptr},
    {"Lab_Hotkey1key", "label", "快捷键:", 286, 195, 53, 21, "", "", "", "", "", nullptr, 0, nullptr},
    {"Cb_Hotkey1key", "combo", "", 335, 188, 52, 26, "deploy.hotkey.1.key", "", "", "", "", kItems_Cb_Hotkey1key, 12, nullptr},
    {"Lab_Hotkey2key", "label", "快捷键:", 286, 229, 53, 21, "", "", "", "", "", nullptr, 0, nullptr},
    {"Cb_Hotkey2key", "combo", "", 335, 222, 52, 26, "deploy.hotkey.2.key", "", "", "", "", kItems_Cb_Hotkey2key, 12, nullptr},
    {"Lab_Hotkey3key", "label", "快捷键:", 286, 263, 53, 21, "", "", "", "", "", nullptr, 0, nullptr},
    {"Cb_Hotkey3key", "combo", "", 335, 256, 51, 26, "deploy.hotkey.3.key", "", "", "", "", kItems_Cb_Hotkey3key, 12, nullptr},
    {"Lab_Hotkey1Tooltip", "label", "程序:", 393, 195, 42, 21, "", "", "", "", "", nullptr, 0, nullptr},
    {"Ed_Hotkey1Tool", "edit", "", 434, 188, 214, 26, "deploy.hotkey.1.tool", "", "", "", "", nullptr, 0, nullptr},
    {"Btn_Hotkey1Tool", "button", "浏览(&K)", 654, 188, 75, 27, "deploy.hotkey.1.tool", "", "", "", "browse", nullptr, 0, nullptr},
    {"Lab_Hotkey2Tooltip", "label", "程序:", 393, 229, 42, 21, "", "", "", "", "", nullptr, 0, nullptr},
    {"Ed_Hotkey2Tool", "edit", "", 434, 222, 214, 26, "deploy.hotkey.2.tool", "", "", "", "", nullptr, 0, nullptr},
    {"Btn_Hotkey2Tool", "button", "浏览(&K)", 653, 222, 75, 27, "deploy.hotkey.2.tool", "", "", "", "browse", nullptr, 0, nullptr},
    {"Ed_Hotkey3Tool", "edit", "", 433, 254, 214, 26, "deploy.hotkey.3.tool", "", "", "", "", nullptr, 0, nullptr},
    {"Btn_Hotkey3Tool", "button", "浏览(&K)", 652, 254, 75, 27, "deploy.hotkey.3.tool", "", "", "", "browse", nullptr, 0, nullptr},
    {"Lab_Hotkey3Tooltip", "label", "程序:", 392, 261, 42, 21, "", "", "", "", "", nullptr, 0, nullptr},
    {"Cb_DM2usetime", "check", "开启安装已用时间", 211, 43, 163, 17, "deploy.showElapsed", "", "", "", "", nullptr, 0, "Gb_DM3_Basic"},
    {"Cb_DM2systime", "check", "显示系统当前时间", 363, 43, 163, 17, "deploy.showSystemTime", "", "", "", "", nullptr, 0, "Gb_DM3_Basic"},
    {"Btn_DM2_Save", "button", "保存(&S)", 643, 311, 89, 27, "", "", "", "", "save", nullptr, 0, nullptr},
};
const int kControlCountSheet2 = static_cast<int>(sizeof(kControlsSheet2) / sizeof(kControlsSheet2[0]));

const ControlSpec kControlsSheet3[] = {
    {"Rb_SmartMoveDocuments", "radio", "智能转移目录", 19, 37, 134, 17, "optimization.documentsSmart", "moveDocuments", "smart", "", "", nullptr, 0, nullptr},
    {"Rb_DiyMoveDocuments", "radio", "指定转移目录", 19, 140, 134, 17, "optimization.documentsSmart", "moveDocuments", "diy", "", "", nullptr, 0, nullptr},
    {"Lab_SmartMoveDocumentsTip", "label", "说明:自动扫描目标系统最大剩余容量的分区，如果条件不成立则不转移。", 19, 68, 701, 37, "", "", "", "", "", nullptr, 0, nullptr},
    {"Lab_MoveDocumentsPath", "label", "转移目录:", 19, 177, 63, 21, "", "", "", "", "", nullptr, 0, nullptr},
    {"Btn_MoveDocuments_Open", "button", "浏览(&O)", 647, 171, 75, 27, "", "", "", "browse", "", nullptr, 0, nullptr},
    {"Lab_DiyMoveDocumentsTip", "label", "说明:转移到指定目录，如果条件不成立则执行智能转移目录机制。", 19, 212, 701, 45, "", "", "", "", "", nullptr, 0, nullptr},
    {"Btn_MoveDocuments_Exit", "button", "退出(&E)", 530, 303, 89, 27, "", "", "", "close", "", nullptr, 0, nullptr},
    {"Btn_MoveDocuments_Save", "button", "保存(&S)", 635, 303, 89, 27, "", "", "", "save", "", nullptr, 0, nullptr},
    {"Lab_Tip_MoveDocuments", "label", "", 21, 312, 487, 17, "", "", "", "", "status", nullptr, 0, nullptr},
    {"Ed_MovePath", "edit", "", 88, 172, 545, 26, "optimization.myDocumentsTarget", "", "", "", "", nullptr, 0, nullptr},
};
const int kControlCountSheet3 = static_cast<int>(sizeof(kControlsSheet3) / sizeof(kControlsSheet3[0]));

const ControlSpec kControlsSheet4[] = {
    {"Rb_SmartMoveFavorites", "radio", "智能转移目录", 19, 37, 134, 17, "optimization.favoritesSmart", "moveFavorites", "smart", "", "", nullptr, 0, nullptr},
    {"Lab_SmartMoveFavoritesTip", "label", "说明:自动扫描目标系统最大剩余容量的分区，如果条件不成立则不转移。", 19, 68, 701, 37, "", "", "", "", "", nullptr, 0, nullptr},
    {"Rb_DiyMoveFavorites", "radio", "指定转移目录", 19, 140, 134, 17, "optimization.favoritesSmart", "moveFavorites", "diy", "", "", nullptr, 0, nullptr},
    {"Lab_MoveFavoritesPath", "label", "转移目录:", 19, 177, 63, 21, "", "", "", "", "", nullptr, 0, nullptr},
    {"Ed_MoveFavorites_Path", "edit", "", 88, 172, 545, 26, "optimization.favoritesTarget", "", "", "", "", nullptr, 0, nullptr},
    {"Btn_MoveFavorites_Open", "button", "浏览(&O)", 647, 171, 75, 27, "", "", "", "browse", "", nullptr, 0, nullptr},
    {"Lab_DiyMoveFavoritesTip", "label", "说明:转移到指定目录，如果条件不成立则执行智能转移目录机制。", 19, 212, 701, 45, "", "", "", "", "", nullptr, 0, nullptr},
    {"Lab_Tip_MoveFavorites", "label", "", 21, 312, 487, 17, "", "", "", "", "status", nullptr, 0, nullptr},
    {"Btn_MoveFavorites_Exit", "button", "退出(&E)", 530, 303, 89, 27, "", "", "", "close", "", nullptr, 0, nullptr},
    {"Btn_MoveFavorites_Save", "button", "保存(&S)", 635, 303, 89, 27, "", "", "", "save", "", nullptr, 0, nullptr},
};
const int kControlCountSheet4 = static_cast<int>(sizeof(kControlsSheet4) / sizeof(kControlsSheet4[0]));

const ControlSpec kControlsSheet6[] = {
    {"Rb_Setip", "radio", "指定一个固定IP地址：", 11, 29, 142, 17, "optimization.ipMode", "ipMode", "fixed", "", "", nullptr, 0, nullptr},
    {"Rb_SetRandomip", "radio", "设置随机IP地址", 11, 76, 142, 17, "optimization.ipMode", "ipMode", "random", "", "", nullptr, 0, nullptr},
    {"Lab_ips", "label", "指定一个IP段:", 32, 112, 121, 21, "", "", "", "", "", nullptr, 0, nullptr},
    {"Lab_Startip", "label", "起始IP:", 376, 112, 73, 21, "", "", "", "", "", nullptr, 0, nullptr},
    {"Lab_Endip", "label", "结束IP:", 555, 112, 73, 21, "", "", "", "", "", nullptr, 0, nullptr},
    {"Lab_SubntMask", "label", "子网掩码:", 32, 192, 121, 21, "", "", "", "", "", nullptr, 0, nullptr},
    {"Ed_SubntMask", "edit", "", 159, 187, 210, 26, "optimization.subnetMask", "", "", "", "", nullptr, 0, nullptr},
    {"Lab_DefaultGateway", "label", "默认网关:", 379, 192, 121, 21, "", "", "", "", "", nullptr, 0, nullptr},
    {"Ed_DefaultGateway", "edit", "", 506, 187, 210, 26, "optimization.gateway", "", "", "", "", nullptr, 0, nullptr},
    {"Lab_PreferredDNS", "label", "首选DNS:", 32, 248, 121, 21, "", "", "", "", "", nullptr, 0, nullptr},
    {"Ed_PreferredDNS", "edit", "", 159, 243, 210, 26, "optimization.dnsPreferred", "", "", "", "", nullptr, 0, nullptr},
    {"Ed_AltenateDNS", "edit", "", 506, 243, 210, 26, "optimization.dnsAlternate", "", "", "", "", nullptr, 0, nullptr},
    {"Lab_AltenateDNS", "label", "备用DNS:", 379, 248, 121, 21, "", "", "", "", "", nullptr, 0, nullptr},
    {"Btn_Setip_Save", "button", "保存(&S)", 627, 295, 89, 27, "", "", "", "save", "", nullptr, 0, nullptr},
    {"Btn_Exit", "button", "退出(&E)", 522, 295, 89, 27, "", "", "", "close", "", nullptr, 0, nullptr},
    {"MlSkinLabel1", "label", "(192.168.1.100)", 375, 25, 121, 21, "", "", "", "", "", nullptr, 0, nullptr},
    {"MlSkinLabel2", "label", "(192.168.1)", 249, 89, 121, 16, "", "", "", "", "", nullptr, 0, nullptr},
    {"MlSkinLabel3", "label", "(2)", 472, 89, 65, 16, "", "", "", "", "", nullptr, 0, nullptr},
    {"MlSkinLabel4", "label", "(254)", 651, 89, 65, 16, "", "", "", "", "", nullptr, 0, nullptr},
    {"MlSkinLabel5", "label", "(255.255.255.0)", 265, 167, 105, 17, "", "", "", "", "", nullptr, 0, nullptr},
    {"MlSkinLabel6", "label", "(192.168.1.1)", 611, 167, 105, 17, "", "", "", "", "", nullptr, 0, nullptr},
    {"Lab_Tip", "label", "", 32, 304, 468, 17, "", "", "", "", "status", nullptr, 0, nullptr},
    {"Ed_setip", "edit", "", 159, 25, 210, 26, "optimization.ipAddress", "", "", "", "", nullptr, 0, nullptr},
    {"Ed_ips", "edit", "", 160, 107, 210, 26, "optimization.ipRandomBase", "", "", "", "", nullptr, 0, nullptr},
    {"Ed_Startip", "number", "", 455, 107, 82, 26, "optimization.ipRandomOctetStart", "", "", "", "", nullptr, 0, nullptr},
    {"Ed_Endip", "number", "", 634, 107, 82, 26, "optimization.ipRandomOctetEnd", "", "", "", "", nullptr, 0, nullptr},
};
const int kControlCountSheet6 = static_cast<int>(sizeof(kControlsSheet6) / sizeof(kControlsSheet6[0]));

const char* const kItems_Cb_MovePageFileDrive[] = {
    "C:",
    "D:",
    "E:",
    "F:",
    "G:",
    "H:",
    "I:",
    "J:",
    "K:",
    "L:",
    "M:",
    "N:",
    "O:",
    "P:",
    "Q:",
    "R:",
    "S:",
    "T:",
    "U:",
    "V:",
    "W:",
    "X:",
    "Y:",
    "Z:",
};
const ControlSpec kControlsSheet7[] = {
    {"Rb_SmartMovePageFile", "radio", "智能转移", 19, 13, 134, 17, "optimization.pageFileSmart", "movePageFile", "smart", "", "", nullptr, 0, nullptr},
    {"Lab_SmartMovePageFileTip", "label", "说明:自动扫描目标系统最大剩余容量的分区，如果条件不成立则不转移。", 19, 44, 701, 37, "", "", "", "", "", nullptr, 0, nullptr},
    {"Rb_DiyMovePageFile", "radio", "指定转移", 19, 84, 134, 17, "optimization.pageFileSmart", "movePageFile", "diy", "", "", nullptr, 0, nullptr},
    {"Gb_DiyMovePageFile", "group", "", 19, 107, 701, 182, "", "", "", "", "", nullptr, 0, nullptr},
    {"Lab_MovePageFileDrive", "label", "指定转移到的盘符:", 3, 12, 110, 21, "", "", "", "", "", nullptr, 0, "Gb_DiyMovePageFile"},
    {"Cb_MovePageFileDrive", "combo", "", 128, 7, 140, 26, "optimization.pageFileDrive", "", "", "", "", kItems_Cb_MovePageFileDrive, 24, "Gb_DiyMovePageFile"},
    {"Lab_MovePageFileDriveTip", "label", "说明: 如果目标系统不存在你选择的盘符则执行智能转移机制。", 283, 12, 366, 21, "", "", "", "", "", nullptr, 0, "Gb_DiyMovePageFile"},
    {"Rb_PageFilevarValue", "radio", "指定虚拟内存值为物理内存的倍数", 3, 52, 214, 17, "optimization.pageFileSizeMode", "pageFileSize", "multiplier", "", "", nullptr, 0, "Gb_DiyMovePageFile"},
    {"Lab_PageFileVMinisize", "label", "虚拟内存最小值倍数:", 3, 90, 119, 21, "", "", "", "", "", nullptr, 0, "Gb_DiyMovePageFile"},
    {"Ed_PageFileVMinisize", "number", "", 128, 85, 140, 26, "optimization.pageFileMinMultiplier", "", "", "", "", nullptr, 0, "Gb_DiyMovePageFile"},
    {"Lab_PageFileVMaxsize", "label", "虚拟内存最大值倍数:", 3, 130, 119, 21, "", "", "", "", "", nullptr, 0, "Gb_DiyMovePageFile"},
    {"Ed_PageFileVMaxsize", "number", "", 128, 125, 140, 26, "optimization.pageFileMaxMultiplier", "", "", "", "", nullptr, 0, "Gb_DiyMovePageFile"},
    {"Rb_PageFileconstValue", "radio", "指定虚拟内存固定值", 339, 52, 214, 17, "optimization.pageFileSizeMode", "pageFileSize", "fixed", "", "", nullptr, 0, "Gb_DiyMovePageFile"},
    {"Lab_PageFileCMinisize", "label", "虚拟内存最小固定值:", 339, 90, 119, 21, "", "", "", "", "", nullptr, 0, "Gb_DiyMovePageFile"},
    {"Ed_PageFileCMinisize", "number", "", 464, 85, 140, 26, "optimization.pageFileMinFixedMb", "", "", "", "", nullptr, 0, "Gb_DiyMovePageFile"},
    {"Lab_PageFileCMaxsize", "label", "虚拟内存最大固定值:", 339, 130, 119, 21, "", "", "", "", "", nullptr, 0, "Gb_DiyMovePageFile"},
    {"Ed_PageFileCMaxsize", "number", "", 464, 125, 140, 26, "optimization.pageFileMaxFixedMb", "", "", "", "", nullptr, 0, "Gb_DiyMovePageFile"},
    {"Lab_Tip_MovePagefile", "label", "", 19, 320, 497, 17, "", "", "", "", "status", nullptr, 0, nullptr},
    {"Btn_MovePageFile_Exit", "button", "退出(&E)", 538, 311, 89, 27, "", "", "", "close", "", nullptr, 0, nullptr},
    {"Btn_MovePageFile_Save", "button", "保存(&S)", 643, 311, 89, 27, "", "", "", "save", "", nullptr, 0, nullptr},
};
const int kControlCountSheet7 = static_cast<int>(sizeof(kControlsSheet7) / sizeof(kControlsSheet7[0]));

const ControlSpec kControlsSheet10[] = {
    {"Gb_Sysattribute", "group", "系统属性信息:", 8, 3, 501, 231, "", "", "", "", "", nullptr, 0, nullptr},
    {"Lab_OemManufacturer", "label", "厂商名称:", 3, 16, 55, 21, "", "", "", "", "", nullptr, 0, "Gb_Sysattribute"},
    {"Ed_OemManufacturer", "edit", "", 64, 11, 105, 26, "oem.manufacturer", "", "", "", "", nullptr, 0, "Gb_Sysattribute"},
    {"Ed_OemProduct", "edit", "", 242, 11, 105, 26, "oem.model", "", "", "", "", nullptr, 0, "Gb_Sysattribute"},
    {"Lab_OemProduct", "label", "系统型号:", 181, 16, 55, 21, "", "", "", "", "", nullptr, 0, "Gb_Sysattribute"},
    {"Lab_OemUrl", "label", "厂商网址:", 3, 48, 55, 21, "", "", "", "", "", nullptr, 0, "Gb_Sysattribute"},
    {"Ed_OemUrl", "edit", "", 64, 43, 283, 26, "oem.supportUrl", "", "", "", "", nullptr, 0, "Gb_Sysattribute"},
    {"Lab_Oemservicetime", "label", "服务时间:", 3, 80, 55, 21, "", "", "", "", "", nullptr, 0, "Gb_Sysattribute"},
    {"Ed_Oemservicetime", "edit", "", 64, 75, 105, 26, "oem.supportHours", "", "", "", "", nullptr, 0, "Gb_Sysattribute"},
    {"Ed_OemTel", "edit", "", 242, 75, 105, 26, "oem.supportPhone", "", "", "", "", nullptr, 0, "Gb_Sysattribute"},
    {"Lab_OemTel", "label", "服务电话:", 181, 80, 55, 21, "", "", "", "", "", nullptr, 0, "Gb_Sysattribute"},
    {"Lab_OemLogo", "label", "厂商图片:", 3, 112, 55, 21, "", "", "", "", "", nullptr, 0, "Gb_Sysattribute"},
    {"Ed_OemLogo", "edit", "", 64, 107, 377, 26, "oem.logo", "", "", "", "", nullptr, 0, "Gb_Sysattribute"},
    {"Btn_OemLogo", "button", "...", 447, 107, 40, 27, "", "", "", "browseOemLogo", "", nullptr, 0, "Gb_Sysattribute"},
    {"Lab_OemRegname", "label", "注册姓名:", 3, 144, 55, 21, "", "", "", "", "", nullptr, 0, "Gb_Sysattribute"},
    {"Ed_OemRegname", "edit", "", 64, 139, 166, 26, "systemInfo.registeredName", "", "", "", "", nullptr, 0, "Gb_Sysattribute"},
    {"Lab_OemRegunit", "label", "使用单位:", 260, 144, 55, 21, "", "", "", "", "", nullptr, 0, "Gb_Sysattribute"},
    {"Ed_OemRegunit", "edit", "", 321, 139, 166, 26, "systemInfo.registeredOrg", "", "", "", "", nullptr, 0, "Gb_Sysattribute"},
    {"Lab_Oemietitle", "label", "IE标题栏:", 3, 176, 55, 21, "", "", "", "", "", nullptr, 0, "Gb_Sysattribute"},
    {"Ed_Oemietitle", "edit", "", 64, 171, 166, 26, "oem.ieTitle", "", "", "", "", nullptr, 0, "Gb_Sysattribute"},
    {"Lab_Oemiebottom", "label", "IE底部:", 260, 176, 55, 21, "", "", "", "", "", nullptr, 0, "Gb_Sysattribute"},
    {"Ed_Oemiebottom", "edit", "", 321, 171, 166, 26, "oem.ieBottom", "", "", "", "", nullptr, 0, "Gb_Sysattribute"},
    {"Gb_Startmenuattribute", "group", "开始菜单信息:", 512, 3, 220, 231, "", "", "", "", "", nullptr, 0, nullptr},
    {"Lab_Oemmenu", "label", "菜单名称:", 3, 8, 55, 21, "", "", "", "", "", nullptr, 0, "Gb_Startmenuattribute"},
    {"Ed_Oemmenu", "edit", "", 64, 3, 105, 26, "oem.menuName", "", "", "", "", nullptr, 0, "Gb_Startmenuattribute"},
    {"Lab_Oemmenutip", "label", "链接说明:", 3, 40, 55, 21, "", "", "", "", "", nullptr, 0, "Gb_Startmenuattribute"},
    {"Ed_Oemmenutip", "edit", "", 64, 35, 105, 26, "oem.menuTip", "", "", "", "", nullptr, 0, "Gb_Startmenuattribute"},
    {"Lab_Oemmenurk", "label", "右键说明:", 3, 72, 55, 21, "", "", "", "", "", nullptr, 0, "Gb_Startmenuattribute"},
    {"Ed_Oemmenurk", "edit", "", 64, 67, 105, 26, "oem.menuRightClick", "", "", "", "", nullptr, 0, "Gb_Startmenuattribute"},
    {"Lab_Oemmenurun", "label", "链接动作:", 3, 104, 55, 21, "", "", "", "", "", nullptr, 0, "Gb_Startmenuattribute"},
    {"Ed_Oemmenurun", "edit", "", 64, 99, 105, 26, "oem.menuAction", "", "", "", "", nullptr, 0, "Gb_Startmenuattribute"},
    {"Lab_Oemmenupic", "label", "菜单图标:", 3, 136, 55, 21, "", "", "", "", "", nullptr, 0, "Gb_Startmenuattribute"},
    {"Ed_Oemmenupic", "edit", "", 64, 131, 105, 26, "oem.menuIcon", "", "", "", "", nullptr, 0, "Gb_Startmenuattribute"},
    {"Btn_Oemmenupic", "button", "...", 177, 132, 40, 27, "oem.menuIcon", "", "", "browseOemMenuIcon", "", nullptr, 0, "Gb_Startmenuattribute"},
    {"Gb_Supportinfo", "group", "技术支持信息:", 8, 240, 724, 68, "", "", "", "", "", nullptr, 0, nullptr},
    {"MM_Supportinfo", "memo", "", 3, -2, 718, 52, "", "", "", "", "", nullptr, 0, "Gb_Supportinfo"},
    {"Btn_OemPreview", "button", "预览(&P)", 548, 313, 89, 27, "", "", "", "oemPreview", "", nullptr, 0, nullptr},
    {"Btn_OemSave", "button", "设置(&S)", 643, 313, 89, 27, "", "", "", "save", "", nullptr, 0, nullptr},
    {"Btn_OemClear", "button", "清除OEM(&C)", 8, 313, 89, 27, "", "", "", "oemClear", "", nullptr, 0, nullptr},
    {"Cb_OemManufacturerlist", "combo", "", 221, 313, 134, 26, "", "", "", "", "", nullptr, 0, nullptr},
    {"Lab_OemManufacturerlist", "label", "预设品牌标识:", 103, 319, 112, 21, "", "", "", "", "", nullptr, 0, nullptr},
};
const int kControlCountSheet10 = static_cast<int>(sizeof(kControlsSheet10) / sizeof(kControlsSheet10[0]));

const ControlSpec kControlsSheet12[] = {
    {"Lv_Tampering", "list", "", 16, 4, 705, 222, "", "", "", "", "tamperList", nullptr, 0, nullptr},
    {"Lab_Tampering", "label", "File:", 16, 236, 82, 18, "", "", "", "", "", nullptr, 0, nullptr},
    {"Ed_Tampering", "edit", "", 104, 232, 425, 26, "", "", "", "", "tamperPath", nullptr, 0, nullptr},
    {"Btn_Tpath", "button", "Browsing(&B)", 537, 232, 89, 27, "", "", "", "browseFile", "", nullptr, 0, nullptr},
    {"Btn_Tfileadd", "button", "Add(&A)", 632, 232, 89, 27, "", "", "", "tamperAdd", "", nullptr, 0, nullptr},
    {"Lab_TamperingTip", "label", "Tamper hints:", 16, 276, 82, 18, "", "", "", "", "", nullptr, 0, nullptr},
    {"Ed_TamperingTip", "edit", "", 104, 272, 617, 26, "", "", "", "", "tamperTip", nullptr, 0, nullptr},
    {"Lab_TamperinguseTip", "label", "加进来的文件会在部署前校验 MD5，值取自添加时的文件内容。", 16, 304, 705, 28, "", "", "", "", "", nullptr, 0, nullptr},
};
const int kControlCountSheet12 = static_cast<int>(sizeof(kControlsSheet12) / sizeof(kControlsSheet12[0]));

const ControlSpec kControlsSheet15[] = {
    {"SA_Gb_UserLogin", "group", "自动登录", 47, 19, 642, 102, "", "", "", "", "", nullptr, 0, nullptr},
    {"SA_Lab_Adminpw", "label", "Administrator密码:", 35, 48, 127, 21, "", "", "", "", "", nullptr, 0, "SA_Gb_UserLogin"},
    {"SA_Ed_Adminpw", "edit", "", 168, 41, 169, 26, "sysprep.autoLogonPassword", "", "", "", "", nullptr, 0, "SA_Gb_UserLogin"},
    {"SA_Lab_Lnum", "label", "自动登录的次数:", 384, 48, 113, 21, "", "", "", "", "", nullptr, 0, "SA_Gb_UserLogin"},
    {"SA_Se_Lnum", "number", "", 511, 41, 74, 26, "sysprep.autoLogonCount", "", "", "", "", nullptr, 0, "SA_Gb_UserLogin"},
    {"SA_Swb_AdminAutoLogon", "check", "", 3, 14, 34, 18, "sysprep.autoLogon", "", "", "", "", nullptr, 0, "SA_Gb_UserLogin"},
    {"SA_Lab_AdminAutoLogon", "label", "当目标计算机启动,自动作为Administrator[含密码]登录", 43, 14, 542, 21, "", "", "", "", "", nullptr, 0, "SA_Gb_UserLogin"},
    {"SA_Gb_hijack", "group", "部署被劫持", 47, 127, 642, 98, "", "", "", "", "", nullptr, 0, nullptr},
    {"SA_Swb_Showbox", "check", "", 3, 51, 34, 18, "deploy.hijackShowTip", "", "", "", "", nullptr, 0, "SA_Gb_hijack"},
    {"SA_Lab_ShowTip", "label", "劫持弹出提示告之用户：", 43, 51, 134, 21, "", "", "", "", "", nullptr, 0, "SA_Gb_hijack"},
    {"SA_Ed_ShowTip", "edit", "", 183, 46, 402, 26, "deploy.hijackTip", "", "", "", "", nullptr, 0, "SA_Gb_hijack"},
    {"SA_Rb_hijack_type1", "radio", "部署主程序被劫持继续安装过程【防流氓封装方式可反劫持】", 3, 11, 366, 17, "deploy.hijackMode", "hijackMode", "continue", "", "", nullptr, 0, "SA_Gb_hijack"},
    {"SA_Rb_hijack_type2", "radio", "部署主程序被劫持终止安装过程", 384, 11, 201, 17, "deploy.hijackMode", "hijackMode", "terminate", "", "", nullptr, 0, "SA_Gb_hijack"},
    {"SA_Gb_oem", "group", "OEM智能识别", 47, 231, 642, 102, "", "", "", "", "", nullptr, 0, nullptr},
    {"SA_Swb_oemlogo", "check", "", 3, 14, 34, 18, "oem.autoBrandInfo", "", "", "", "", nullptr, 0, "SA_Gb_oem"},
    {"SA_Lab_oemlogo", "label", "遇品牌电脑则设置相应品牌计算机属性", 43, 14, 254, 21, "", "", "", "", "", nullptr, 0, "SA_Gb_oem"},
};
const int kControlCountSheet15 = static_cast<int>(sizeof(kControlsSheet15) / sizeof(kControlsSheet15[0]));

const ControlSpec kControlsSheet16[] = {
    {"Lv_Hotfix", "list", "", 3, 3, 734, 282, "", "", "", "", "", nullptr, 0, nullptr},
    {"Lab_Hotfixpath", "label", "补丁所在目录:", 3, 318, 86, 18, "", "", "", "", "", nullptr, 0, nullptr},
    {"Btn_Hotfixinstall", "button", "安装(&R)", 643, 313, 89, 27, "", "", "", "hotfixInstall", "", nullptr, 0, nullptr},
    {"Btn_Hotfixpath", "button", "浏览(&B)", 548, 313, 89, 27, "", "", "", "hotfixBrowse", "", nullptr, 0, nullptr},
    {"Ed_Hotfixpath", "edit", "", 95, 314, 447, 26, "", "", "", "", "", nullptr, 0, nullptr},
};
const int kControlCountSheet16 = static_cast<int>(sizeof(kControlsSheet16) / sizeof(kControlsSheet16[0]));

const TabSpec kTabSheet1 = {
    "MlSkinTabSheet1",
    "模块1设置",
    "模块1设置：四套模块里「四格进度」这一套的配色与四段文字（SC 的 Gb_DM1_Fontset / Gb_DM1_Probarset / Gb_DM1_Textset）",
    kControlsSheet1,
    kControlCountSheet1,
};

const TabSpec kTabSheet2 = {
    "MlSkinTabSheet2",
    "模块2设置",
    "模块2设置：进度条样式（Gb_DM3_Pbset）+ 基本设置（Gb_DM3_Basic：字体颜色、快捷键启动程序三格、已用时间/系统时间）",
    kControlsSheet2,
    kControlCountSheet2,
};

const TabSpec kTabSheet3 = {
    "MlSkinTabSheet3",
    "转移文档",
    "转移文档：SC 用两个单选区分「智能转移目录」与「指定转移目录」",
    kControlsSheet3,
    kControlCountSheet3,
};

const TabSpec kTabSheet4 = {
    "MlSkinTabSheet4",
    "转移收藏夹",
    "转移收藏夹：与转移文档同构",
    kControlsSheet4,
    kControlCountSheet4,
};

const TabSpec kTabSheet5 = {
    "MlSkinTabSheet5",
    "新增用户",
    "新增用户：账号/组/密码的落地方式待定，本轮不做",
    nullptr,
    0,
};

const TabSpec kTabSheet6 = {
    "MlSkinTabSheet6",
    "预置IP",
    "预置IP：固定 IP 或「随机 IP = 网段基址 + 末段范围」",
    kControlsSheet6,
    kControlCountSheet6,
};

const TabSpec kTabSheet7 = {
    "MlSkinTabSheet7",
    "转移虚拟内存",
    "转移虚拟内存：智能/指定盘符 + 大小（按物理内存倍数 或 固定值）",
    kControlsSheet7,
    kControlCountSheet7,
};

const TabSpec kTabSheet8 = {
    "MlSkinTabSheet8",
    "固定文件",
    "固定文件：主窗体字段已实现，这里的清单页待下一轮",
    nullptr,
    0,
};

const TabSpec kTabSheet9 = {
    "MlSkinTabSheet9",
    "取消固定",
    "取消固定：同上",
    nullptr,
    0,
};

const TabSpec kTabSheet10 = {
    "MlSkinTabSheet10",
    "OEM",
    "OEM：系统属性 / 技术支持 / 开始菜单三组（注册姓名单位、IE 标题与底部、开始菜单项五项）",
    kControlsSheet10,
    kControlCountSheet10,
};

const TabSpec kTabSheet11 = {
    "MlSkinTabSheet11",
    "选择网络",
    "选择网络：主窗体已能配置，这里的详细页待下一轮",
    nullptr,
    0,
};

const TabSpec kTabTrueTrans = {
    "TrueTrans",
    "TrueTrans",
    "TrueTrans 是 SC 的会员版部署模式，本工具不做",
    nullptr,
    0,
};

const TabSpec kTabSheet13 = {
    "MlSkinTabSheet13",
    "登录",
    "登录：SC 这一页是「登录系统总裁装机联盟」+ VIP 特权（计费ID/生成授权文件/退出当前用户），属宪章 §7 禁止的联盟账户体系，整页不做",
    nullptr,
    0,
};

const TabSpec kTabSheet12 = {
    "MlSkinTabSheet12",
    "文件锁定",
    "文件锁定：防篡改清单（SC 这一页内嵌三层子页，另外两层是 §7 红线，已整页删掉）",
    kControlsSheet12,
    kControlCountSheet12,
};

const TabSpec kTabSheet14 = {
    "MlSkinTabSheet14",
    "图片部署",
    "图片部署：这一页是 SC 图形化部署外壳的皮肤设置（进度条样式/字体颜色/取色/快捷键启动程序/已用时间/系统时间）。我们的部署端是命令行 + 结构化进度通道，没有那个外壳，做出来也是存了不生效的设置 —— 等真做图形化部署（宪章里 Direct2D 自绘后置）再来",
    nullptr,
    0,
};

const TabSpec kTabSheet15 = {
    "MlSkinTabSheet15",
    "封装高级设置",
    "封装高级设置：自动登录 / 部署被劫持 / OEM 智能识别",
    kControlsSheet15,
    kControlCountSheet15,
};

const TabSpec kTabSheet16 = {
    "MlSkinTabSheet16",
    "补丁安装",
    "补丁安装：扫描 .msu / .cab / .exe → dism /online /add-package；装完提示重启",
    kControlsSheet16,
    kControlCountSheet16,
};

const TabSpec kTabSheet17 = {
    "MlSkinTabSheet17",
    "End",
    "End：SC 的内部结束页，没有界面内容",
    nullptr,
    0,
};

const TabSpec kTabSheet18 = {
    "MlSkinTabSheet18",
    "MlSkinTabSheet18",
    "空页（Caption 未本地化），不做",
    nullptr,
    0,
};

const TabSpec* const kTabs[] = {
    &kTabSheet1,
    &kTabSheet2,
    &kTabSheet3,
    &kTabSheet4,
    &kTabSheet5,
    &kTabSheet6,
    &kTabSheet7,
    &kTabSheet8,
    &kTabSheet9,
    &kTabSheet10,
    &kTabSheet11,
    &kTabTrueTrans,
    &kTabSheet13,
    &kTabSheet12,
    &kTabSheet14,
    &kTabSheet15,
    &kTabSheet16,
    &kTabSheet17,
    &kTabSheet18,
};
const int kTabCount = static_cast<int>(sizeof(kTabs) / sizeof(kTabs[0]));

} // namespace
