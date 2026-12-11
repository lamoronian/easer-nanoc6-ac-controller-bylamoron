// home_fabric.h — 「Home に登録済みか」の判断（純粋。CHIP にも Arduino にも触らない）
//
// 温度計を登録した本体は、FabricTable に本体専用のファブリック（roomfab）を持つ。これを数えると、
// Home から外されても「登録済み」のままになり、登録待ちに戻れない。FabricTable の番号の並びから、
// 本体専用のファブリックを除いて 1 つでも残るかを返す。
#pragma once
#include <stddef.h>
#include <stdint.h>

namespace homefabric {

// fabricIndexes[0..n)：FabricTable にあるファブリックの番号。haveOwn が false なら ownIndex は見ない。
// 本体専用のファブリック以外が 1 つでもあれば true
bool anyHome(const uint8_t* fabricIndexes, size_t n, bool haveOwn, uint8_t ownIndex);

}  // namespace homefabric
