// SPDX-License-Identifier: GPL-3.0-only
//! Derive the menu's resident glyphs from the same sorted table as the SDK.
use std::{env, fs, path::PathBuf};

const FONT: &str = "../../vendor/fusion-pixel/mono12.bin";
const LABELS: &str = concat!(
    "简繁体體中文漢汉字国國日語语本韓韩版游戏遊戲文件夹夾目錄录程序名存档檔保存读取讀取",
    "開始开始主菜单單设置設置系统系統返回测试測試新建资料資料下載下载音乐音樂视频圖片图片模拟模擬器",
    "第零一二三四五六七八九十上下左右大小前后後空白我的动作動作冒险險世界传传奇傳奇故事勇者物語龍龙王",
    "合集超级級超人快打格斗战戰神版美欧歐台臺日英汉化漢化最终最終幻想任天堂马馬里奥奧火山水风風光之剑劍",
    "魔法星空梦夢時时间間代金银銀宝寶可红紅蓝藍黑白精灵靈赛车賽車对戰対戦体験版保存選択追加決定削除設定言語画面音量",
    "게임파일폴더한글한국어일본중국저장시작설정테스트버전선택새화면",
);

fn main() {
    println!("cargo:rerun-if-changed={FONT}");
    let data = fs::read(FONT).unwrap();
    let mut common = Vec::new();
    for record in data.chunks_exact(21) {
        let code = u32::from_be_bytes([0, record[0], record[1], record[2]]) >> 1;
        if matches!(code, 32..=126 | 0x3000..=0x30ff | 0x3130..=0x318f | 0xff01..=0xff9f)
            || LABELS.contains(char::from_u32(code).unwrap())
        {
            common.extend_from_slice(record);
        }
    }
    let out = PathBuf::from(env::var_os("OUT_DIR").unwrap());
    fs::write(out.join("common12.bin"), common).unwrap();
}
