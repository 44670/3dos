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
    #[cfg(feature = "indexed-font")]
    write_index(&out, &data);
}

// One directory entry per Unicode page. Each populated page has 16 groups
// of 16 scalars. Store a presence mask and the first bitmap's index together.
#[cfg(feature = "indexed-font")]
fn write_index(out: &std::path::Path, data: &[u8]) {
    let mut pages = Vec::<u16>::new();
    let mut groups = vec![0u32; 16]; // Absent pages share the empty group.
    let mut bitmaps = Vec::new();
    let mut full = Vec::new();
    let mut last = 0;
    assert!(data.len().is_multiple_of(21));
    for (index, record) in data.chunks_exact(21).enumerate() {
        let triple = |b: &[u8]| u32::from_be_bytes([0, b[0], b[1], b[2]]);
        let code = (triple(record) >> 1) as usize;
        assert!(code > last && index <= u16::MAX as usize);
        last = code;
        let page = code >> 8;
        if page >= pages.len() {
            pages.resize(page + 1, 0);
            pages[page] = u16::try_from(groups.len()).unwrap();
            groups.resize(groups.len() + 16, 0);
        }
        let group = &mut groups[usize::from(pages[page]) + (code >> 4 & 15)];
        if *group == 0 {
            *group = index as u32;
        }
        *group |= 1 << (16 + (code & 15));

        // Most glyphs leave the top row and right column blank. Three
        // words each hold two 11-bit rows and ten bits of a third. The last
        // word holds the other two rows, three spill bits and the width.
        let mut rows = [0u32; 12];
        for (pair, bytes) in rows.chunks_exact_mut(2).zip(record[3..].chunks_exact(3)) {
            pair[0] = triple(bytes) >> 12;
            pair[1] = triple(bytes) & 0xfff;
        }
        let mut words = [0u32; 4];
        if rows[0] != 0 || rows.iter().any(|row| row & 1 != 0) {
            words[0] = u32::try_from(full.len() / 21).unwrap();
            words[3] = 1 << 31;
            full.extend_from_slice(record);
        } else {
            for (i, chunk) in rows[1..10].chunks_exact(3).enumerate() {
                words[i] = chunk[0] >> 1 | chunk[1] << 10 | (chunk[2] >> 2) << 22;
                words[3] |= (chunk[2] & 2) << (21 + i);
            }
            words[3] |= rows[10] >> 1 | rows[11] << 10;
        }
        words[3] |= u32::from(record[2] & 1) << 25;
        bitmaps.extend(words.into_iter().flat_map(u32::to_le_bytes));
    }
    let pages: Vec<_> = pages.into_iter().flat_map(u16::to_le_bytes).collect();
    let groups: Vec<_> = groups.into_iter().flat_map(u32::to_le_bytes).collect();
    fs::write(out.join("pages12.bin"), pages).unwrap();
    fs::write(out.join("groups12.bin"), groups).unwrap();
    fs::write(out.join("indexed12.bin"), bitmaps).unwrap();
    fs::write(out.join("full12.bin"), full).unwrap();
}
