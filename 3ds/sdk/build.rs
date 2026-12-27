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

// Each glyph can use three 12x4 strips or three 4x12 strips. Store either
// shape in three words so the renderer needs just three direct lookups.
#[cfg(feature = "indexed-font")]
type Strips = [[u16; 3]; 3];

#[cfg(feature = "indexed-font")]
fn split_glyph(record: &[u8]) -> [Strips; 2] {
    let mut rows = [0u16; 12];
    for (pair, bytes) in rows.chunks_exact_mut(2).zip(record[3..].chunks_exact(3)) {
        pair[0] = u16::from_be_bytes([bytes[0], bytes[1]]) >> 4;
        pair[1] = u16::from_be_bytes([bytes[1], bytes[2]]) & 0xfff;
    }
    let mut horizontal = [[0; 3]; 3];
    let mut vertical = [[0; 3]; 3];
    for (band, rows) in rows.chunks_exact(4).enumerate() {
        for col in 0..3 {
            // Place the fourth row in the high nibbles of the first three.
            let shift = col * 4;
            horizontal[band][col] = rows[col] | (((rows[3] >> shift) & 15) << 12);
            for (i, row) in rows.iter().enumerate() {
                vertical[col][band] |= ((row >> shift) & 15) << (4 * i);
            }
        }
    }
    [horizontal, vertical]
}

// One directory entry per Unicode page. Each populated page has 16 groups
// of 16 scalars. Store a presence mask and the first bitmap's index together.
#[cfg(feature = "indexed-font")]
fn write_index(out: &std::path::Path, data: &[u8]) {
    use std::collections::HashMap;

    // Charge each strip equally to the glyphs that use it. Fixed-point costs
    // and first-use numbering give identical tables on every build host.
    let layouts: Vec<_> = data.chunks_exact(21).map(split_glyph).collect();
    let mut counts = HashMap::<_, u32>::new();
    for strip in layouts.iter().flatten().flatten() {
        *counts.entry(*strip).or_default() += 1;
    }
    let cost = |layout: &Strips| layout.iter().map(|s| (1 << 24) / counts[s]).sum::<u32>();

    let mut pages = Vec::<u16>::new();
    let mut groups = vec![0u32; 16]; // Absent pages share the empty group.
    let mut bitmaps = Vec::new();
    let mut strips = Vec::new();
    let mut ids = HashMap::new();
    let mut last = 0;
    assert!(data.len().is_multiple_of(21));
    for (index, (record, [horizontal, vertical])) in data.chunks_exact(21).zip(layouts).enumerate()
    {
        let code = (u32::from_be_bytes([0, record[0], record[1], record[2]]) >> 1) as usize;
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

        let use_columns = cost(&vertical) < cost(&horizontal);
        let layout = if use_columns { vertical } else { horizontal };
        let mut refs = layout.map(|strip| {
            *ids.entry(strip).or_insert_with(|| {
                let id = u16::try_from(strips.len() / 6).unwrap();
                assert!(id < 0x8000, "too many unique Mono 12 strips");
                strips.extend(strip.into_iter().flat_map(u16::to_le_bytes));
                id
            })
        });
        refs[0] |= u16::from(record[2] & 1) << 15;
        refs[1] |= u16::from(use_columns) << 15;
        bitmaps.extend(refs.into_iter().flat_map(u16::to_le_bytes));
    }
    let pages: Vec<_> = pages.into_iter().flat_map(u16::to_le_bytes).collect();
    let groups: Vec<_> = groups.into_iter().flat_map(u32::to_le_bytes).collect();
    fs::write(out.join("pages12.bin"), pages).unwrap();
    fs::write(out.join("groups12.bin"), groups).unwrap();
    fs::write(out.join("indexed12.bin"), bitmaps).unwrap();
    fs::write(out.join("strips12.bin"), strips).unwrap();
}
