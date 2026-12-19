# Changelog

本项目所有值得注意的变更都记在这里。格式取自
[Keep a Changelog](https://keepachangelog.com/zh-CN/1.1.0/)。

---

## [Unreleased]

---

## [0.3.0] — 2026-12-19

### 变更(影响消费者):ref 换代 —— 带 type,写入只走一个口

**这是破坏性变更,消费者必须重编、且部分调用点要改。**

原来 `ref` 只有「槽位 + 宽度」——**类型盲**。于是 `set` 只能比宽度、字符串要
手工补满宽、校验/打印/深拷贝全接不上 reflect(那套类型元数据是白搭的)。

现在 ref 带 **`shrewd_basic_reflect_type_t *type`**,两套类型系统合流:

| 旧 | 新 |
|---|---|
| `ref_init(ref, slot, size)` | **`ref_bind(ref, type, slot)`** —— 名字对齐「借用」的语义;`ref_bind_raw(ref, slot, size)` 是逃生舱 |
| — | **`ref_own(ref, type)`** / **`ref_own_raw(ref, size)`** —— ref 自己分配、`ref_dispose` 释放,调用方不再拿裸指针 |
| `ref_set(ref, value, size)` | **`ref_set(ref, value)`** —— 宽度从 type 来,少一个能填错的地方 |
| — | **`ref_set_str(ref, text)`** —— 写文本:拷到 NUL、**零填充**、超长截断 |
| — | `ref_rebind` / `ref_dispose` / `ref_size` / 标量 `set_i32`/`get_i32`/`set_u32`/`get_u32` |
| — | **`ref_batch_begin` / `ref_batch_end`** —— 攒一批写、一次通知 |
| — | `computed_init(..., type, slot)` + `computed_init_raw` |

**`ref_set` 现在写前校验**(`reflect_check` 走遍类型图的 `ops->check`,非法值
不进数据);**持有指针的类型走深拷贝**(`release` 旧 + `copy_into` 新),
没 `ops` 的类型 memcpy 就是完整拷贝。

**三条安全规矩**:

- `bind`/`own` 是**初始化**,会清订阅链;`rebind` **保留订阅**;
- 声明了 `ops->copy`/`ops->copy_into` 的类型(持有指针)**不许浅拷贝** ——
  共享指针之后两边各 release 一次就是双释放。`ref_set` 宁可拒;
- 只有 `destroy` 没 `release`、只有 `copy` 没 `copy_into` 的类型都**拒**,
  放不了一半不猜。

### 新增:reflect 的两个口子

- **`ops->release(pointee)`** + `shrewd_basic_reflect_release()` ——
  放掉它持有的一切、**不动对象本身**(`destroy` 去掉最后那一下);
- **`ops->copy_into(dst, src)`** + `shrewd_basic_reflect_copy_into()` ——
  把内容克隆进**给定的**根(`copy` 去掉「分配新根」)。

这两个是「深拷贝进定长槽位」的配套 —— 只补一个不够。

### 新增:doxygen 补齐

20 处公共接口补了 doxygen(`json` 的类型转换、`dbus` 的事务/观测/订阅/写入口/
批量)。**公开接口必带 doxygen** 现在由 lvgl-vue 的 style gate 跨仓管住。

### 迁移

- `ref_init` → `ref_bind`(改名,**不留废弃转接**);
- `computed_init` 带 type;
- 全部调用点换 `ref_bind_raw`/`ref_own_raw`(类型化是下一步,不假装做了)。

### 已知缺口

`ref_set` 的**字符串零填充**挂在 `ref_set_str`,不在 `ref_set` 里猜 kind ——
内置串类型(`string`/`string16`/`string32`)是**指针型**,定长字符数组要调用方
自己声明,猜不准。

---

## [0.2.0] 及更早

见 git 历史。
