/* Callers of tk_def_int (0x30141790) */

/* === Caller FUN_300b5a44 @ 300b5a44 (ref from 300b5a60) === */

undefined4 FUN_300b5a44(undefined4 param_1,undefined4 param_2,undefined4 param_3,undefined4 param_4)

{
  int iVar1;
  undefined4 uStack_18;
  undefined4 uStack_14;
  undefined4 uStack_10;
  undefined4 uStack_c;
  
  uStack_18 = 0;
  uStack_14 = uRam300b5bf0;
  uStack_10 = param_3;
  uStack_c = param_4;
  tk_def_int(1,&uStack_18);
  tk_def_int(0x1c,&uStack_18);
  uStack_10 = 0x300b59cc;
  uStack_14 = 0;
  iVar1 = FUN_300c4650(&uStack_14);
  if (-1 < iVar1) {
    return 0;
  }
  do {
                    /* WARNING: Do nothing block with infinite loop */
  } while( true );
}


/* === Caller FUN_3000251a @ 3000251a (ref from 30002530) === */

/* WARNING: Globals starting with '_' overlap smaller symbols at the same address */

void FUN_3000251a(int param_1)

{
  ushort auStack_20 [2];
  undefined4 uStack_1c;
  undefined4 uStack_18;
  int iStack_c;
  
  FUN_3017d372();
  uStack_1c = 1;
  uStack_18 = _DAT_300028ac;
  tk_def_int(0x52,&uStack_1c);
  FUN_30131570(0xc,auStack_20);
  FUN_301314e8(7,0x10);
  FUN_301314e8(0xc,auStack_20[0] & 0xef);
  FUN_30131570(0xd,auStack_20);
  FUN_301314e8(8,1);
  FUN_301314e8(0xd,(uint)((byte)auStack_20[0] >> 1) << 1);
  FUN_30131570(0xb,auStack_20);
  FUN_301314e8(6,1);
  FUN_301314e8(0xb,(uint)((byte)auStack_20[0] >> 1) << 1);
  FUN_3021b3d8(0x52,0);
  tk_get_mpf(*_DAT_300028a4,&iStack_c,0);
  *(undefined2 *)(iStack_c + 4) = 1;
  *(undefined2 *)(iStack_c + 6) = 7;
  *(short *)(iStack_c + 8) = (short)*_DAT_300028a8;
  *(undefined2 *)(iStack_c + 10) = 0;
  tk_snd_mbx(*(undefined2 *)(param_1 + 8),iStack_c);
  return;
}


/* === Caller FUN_301c1fa4 @ 301c1fa4 (ref from 301c1fea) === */

/* WARNING: Globals starting with '_' overlap smaller symbols at the same address */

undefined4 FUN_301c1fa4(void)

{
  undefined4 *puVar1;
  undefined4 uVar2;
  undefined4 *puVar3;
  
  puVar1 = _DAT_301c2398;
  puVar3 = (undefined4 *)*_DAT_301c2398;
  if (puVar3 == (undefined4 *)0x0) {
    return _DAT_301c239c;
  }
  if (puVar3[0x11] == 0) {
    tk_ter_tsk(puVar3[1]);
    tk_del_tsk(puVar3[1]);
    tk_del_mtx(puVar3[0xc]);
    tk_del_mtx(puVar3[0xd]);
    tk_del_mtx(puVar3[0xe]);
    tk_del_flg(puVar3[0xf]);
    tk_del_flg(puVar3[0x10]);
    tk_def_int(0x2e,0);
    FUN_303289a4(puVar3[2],0x1000);
    FUN_30319a34(puVar3[2]);
    FUN_30218838(0x19,0,0);
    FUN_30218838(0xc,0,0);
    uVar2 = FUN_3021f8b4(*puVar3);
    FUN_3021fa60(puVar3);
    *puVar1 = 0;
    return uVar2;
  }
  return _DAT_301c23a0;
}


/* === Caller FUN_301c2b64 @ 301c2b64 (ref from 301c2c22) === */

/* WARNING: Globals starting with '_' overlap smaller symbols at the same address */

int FUN_301c2b64(void)

{
  int *piVar1;
  int *piVar2;
  undefined4 uVar3;
  undefined4 *puVar4;
  int iVar5;
  int iVar6;
  bool bVar7;
  undefined4 uStack_90;
  undefined4 uStack_8c;
  undefined4 uStack_88;
  undefined4 uStack_84;
  undefined4 uStack_80;
  undefined4 *puStack_74;
  undefined4 uStack_70;
  undefined4 uStack_60;
  undefined4 uStack_5c;
  undefined4 *puStack_50;
  undefined4 uStack_4c;
  undefined4 uStack_48;
  undefined4 uStack_44;
  undefined4 uStack_40;
  undefined1 auStack_1c [4];
  undefined4 uStack_18;
  
  piVar1 = _DAT_301c2d14;
  if (*_DAT_301c2d14 != 0) {
    return _DAT_301c2d20;
  }
  puVar4 = (undefined4 *)FUN_3021f948(0x58);
  if (puVar4 == (undefined4 *)0x0) {
    return _DAT_301c2d24;
  }
  puVar4[5] = 0;
  puVar4[6] = 0;
  puVar4[3] = 0;
  puVar4[4] = 0;
  puVar4[9] = 0;
  puVar4[10] = 0;
  uVar3 = _DAT_301c2d28;
  puVar4[0x11] = 0;
  iVar5 = FUN_30319988(uVar3,0x1000,0x1c,&uStack_8c);
  if (-1 < iVar5) {
    iVar5 = FUN_30328958(uStack_8c,0x40);
    bVar7 = iVar5 < 0;
    do {
      if (bVar7) goto LAB_301c2cca;
      puVar4[2] = uStack_8c;
      piVar2 = _DAT_301c2d14;
      *piVar1 = (int)puVar4;
      iVar5 = FUN_3021f5bc(piVar2,auStack_1c,&uStack_18);
      bVar7 = true;
    } while (iVar5 < 0);
    *puVar4 = uStack_18;
    FUN_30218798();
    uStack_70 = 2;
    puStack_74 = puVar4;
    iVar5 = tk_cre_mtx(&puStack_74);
    if (-1 < iVar5) {
      puVar4[0xc] = iVar5;
      iVar5 = tk_cre_mtx(&puStack_74);
      if (-1 < iVar5) {
        puVar4[0xd] = iVar5;
        iVar5 = tk_cre_mtx(&puStack_74);
        if (-1 < iVar5) {
          puVar4[0xe] = iVar5;
          uStack_88 = 0;
          uStack_84 = 0;
          uStack_80 = 0;
          iVar6 = tk_cre_flg(&uStack_88);
          puVar4[0x10] = iVar6;
          if (-1 < iVar6) {
            iVar6 = tk_cre_flg(&uStack_88);
            puVar4[0xf] = iVar6;
            if (-1 < iVar6) {
              uStack_60 = 1;
              uStack_5c = _DAT_301c2d2c;
              iVar5 = tk_def_int(0x2e,&uStack_60);
              if (-1 < iVar5) {
                FUN_30218838(0x19,_DAT_301c2d30,puVar4);
                FUN_30218838(0xc,_DAT_301c2d34,puVar4);
                uStack_48 = _DAT_301c2d38;
                uStack_40 = 0x800;
                uStack_4c = 1;
                puStack_50 = puVar4;
                iVar5 = FUN_303216fc(0x301c2d3c,&uStack_90,1);
                if (iVar5 < 1) {
                  iVar5 = _DAT_301c2cec;
                }
                else {
                  uStack_44 = uStack_90;
                  iVar5 = tk_cre_tsk(&puStack_50);
                  if (-1 < iVar5) {
                    puVar4[1] = iVar5;
                    iVar5 = tk_sta_tsk(iVar5,puVar4);
                    if (-1 < iVar5) {
                      return iVar5;
                    }
                    tk_del_tsk(puVar4[1]);
                  }
                }
                FUN_30218838(0x19,0,0);
                FUN_30218838(0xc,0,0);
                tk_def_int(0x2e,0);
              }
              tk_del_flg(puVar4[0xf]);
            }
            tk_del_flg(puVar4[0x10]);
          }
          tk_del_mtx(puVar4[0xe]);
        }
        tk_del_mtx(puVar4[0xd]);
      }
      tk_del_mtx(puVar4[0xc]);
    }
    FUN_3021f8b4(*puVar4);
LAB_301c2cca:
    FUN_30319a34(puVar4[2]);
  }
  FUN_3021fa60(puVar4);
  *piVar1 = 0;
  return iVar5;
}


/* === Caller FUN_30218798 @ 30218798 (ref from 3021881e) === */

/* WARNING: Globals starting with '_' overlap smaller symbols at the same address */

undefined4 FUN_30218798(void)

{
  undefined1 *puVar1;
  int iVar2;
  int iVar3;
  int iVar4;
  undefined4 uVar5;
  int iVar6;
  undefined4 uStack_24;
  undefined4 uStack_20;
  
  puVar1 = _DAT_3021891c;
  uVar5 = 0;
  if (*(int *)(_DAT_3021891c + 4) != 1) {
    FUN_3021b438(0x45);
    iVar3 = _DAT_30218924;
    iVar2 = 0;
    iVar4 = _DAT_30218924 + 0xf0;
    do {
      iVar6 = iVar2 * 8;
      *(undefined1 *)(iVar4 + iVar2) = 0;
      iVar2 = iVar2 + 1;
      *(undefined4 *)(iVar3 + iVar6) = 0;
    } while (iVar2 < 0x1e);
    *puVar1 = 0;
    puVar1[1] = 0;
    iVar3 = _DAT_30218920;
    iVar2 = 0;
    do {
      iVar4 = iVar2 * 0xc;
      iVar2 = iVar2 + 1;
      *(undefined1 *)(iVar3 + iVar4) = 0;
      iVar4 = iVar4 + iVar3;
      *(undefined4 *)(iVar4 + 4) = 0;
      *(undefined1 *)(iVar4 + 8) = 0;
    } while (iVar2 < 0x3c);
    iVar3 = FUN_30218a20();
    if (iVar3 == 0) {
      iVar3 = FUN_30218a72();
      if (iVar3 == 0) {
        FUN_3021b3d8(0x45,0);
        *(undefined4 *)(puVar1 + 4) = 1;
        return 0;
      }
      FUN_30218688();
      if (-1 < *(int *)(puVar1 + 0xc)) {
        tk_del_tsk();
        *(undefined4 *)(puVar1 + 0xc) = 0xffffffff;
      }
      if (-1 < *(int *)(puVar1 + 8)) {
        tk_del_flg();
        *(undefined4 *)(puVar1 + 8) = 0xffffffff;
      }
      uStack_24 = 1;
      uStack_20 = 0;
      tk_def_int(0x45,&uStack_24);
    }
    else {
      FUN_30218688();
    }
    uVar5 = 0xffffffff;
  }
  return uVar5;
}


/* === Caller FUN_30218a72 @ 30218a72 (ref from 30218ace) === */

/* WARNING: Globals starting with '_' overlap smaller symbols at the same address */

undefined4 FUN_30218a72(void)

{
  int iVar1;
  int iVar2;
  undefined4 uStack_6c;
  undefined4 uStack_68;
  undefined4 uStack_5c;
  undefined4 uStack_58;
  undefined4 uStack_54;
  undefined4 uStack_50;
  undefined4 uStack_4c;
  undefined4 uStack_48;
  undefined4 uStack_44;
  undefined4 uStack_40;
  undefined4 uStack_3c;
  undefined4 uStack_38;
  undefined4 uStack_28;
  undefined4 uStack_24;
  undefined4 uStack_20;
  
  uStack_28 = 0;
  uStack_24 = 0;
  uStack_20 = 0;
  iVar1 = tk_cre_flg(&uStack_28);
  iVar2 = _DAT_30218ae0;
  *(int *)(_DAT_30218ae0 + 8) = iVar1;
  if (-1 < iVar1) {
    uStack_5c = 0;
    uStack_54 = _DAT_30218af0;
    uStack_50 = 8;
    uStack_44 = 0;
    uStack_38 = 0;
    uStack_3c = 0;
    uStack_40 = 0;
    uStack_48 = 0;
    uStack_4c = 0x2000;
    uStack_58 = 1;
    iVar1 = tk_cre_tsk(&uStack_5c);
    *(int *)(iVar2 + 0xc) = iVar1;
    if ((-1 < iVar1) && (iVar2 = tk_sta_tsk(iVar1,0), iVar2 == 0)) {
      uStack_6c = 1;
      uStack_68 = _DAT_30218af4;
      iVar2 = tk_def_int(0x45,&uStack_6c);
      if (iVar2 == 0) {
        return 0;
      }
    }
  }
  return 0xffffffff;
}


/* === Caller FUN_301827b6 @ 301827b6 (ref from 30182848) === */

/* WARNING: Globals starting with '_' overlap smaller symbols at the same address */

int FUN_301827b6(int *param_1)

{
  int *piVar1;
  int iVar2;
  undefined4 uStack_24;
  undefined4 uStack_20;
  undefined4 uStack_1c;
  undefined4 uStack_18;
  
  uStack_24 = 0;
  uStack_20 = 0;
  uStack_1c = 0;
  uStack_18 = 0;
  iVar2 = FUN_3021f948(0x48);
  piVar1 = _DAT_301828f0;
  *_DAT_301828f0 = iVar2;
  if (iVar2 == 0) {
    return _DAT_301828f8;
  }
  *param_1 = iVar2;
  zero_fill(iVar2,0x48);
  *(undefined4 *)(*param_1 + 0x18) = 0;
  *(undefined4 *)(*param_1 + 0x1c) = 0;
  *(undefined4 *)(*param_1 + 0x20) = 0;
  *(undefined4 *)(*param_1 + 0x24) = 0;
  *(undefined4 *)(*param_1 + 0x28) = 0x102;
  *(undefined4 *)(*param_1 + 0x2c) = 0xf0;
  *(undefined4 *)(*param_1 + 0x30) = 6;
  *(undefined4 *)(*param_1 + 0x34) = 0xc;
  *(undefined4 *)(*param_1 + 0x38) = 0x152;
  *(undefined4 *)(*param_1 + 0x3c) = 0x140;
  *(undefined4 *)(*param_1 + 0x40) = 6;
  *(undefined4 *)(*param_1 + 0x44) = 0xc;
  iVar2 = FUN_3018278c(*param_1);
  if (iVar2 == 0) {
    uStack_24 = 1;
    uStack_20 = _DAT_301828fc;
    iVar2 = tk_def_int(0x34,&uStack_24);
    if (-1 < iVar2) {
      return iVar2;
    }
    FUN_30182744(*piVar1);
  }
  FUN_3021fa60(*piVar1);
  *piVar1 = 0;
  *param_1 = 0;
  return iVar2;
}


/* === Caller FUN_3018285c @ 3018285c (ref from 30182864) === */

/* WARNING: Globals starting with '_' overlap smaller symbols at the same address */

void FUN_3018285c(undefined4 param_1)

{
  tk_def_int(0x34,0);
  FUN_30182744(param_1);
  FUN_3021fa60(param_1);
  *_DAT_301828f0 = 0;
  return;
}


/* === Caller FUN_301be96c @ 301be96c (ref from 301be986) === */

/* WARNING: Globals starting with '_' overlap smaller symbols at the same address */

undefined4 FUN_301be96c(void)

{
  int *piVar1;
  undefined4 uVar2;
  
  piVar1 = _DAT_301bed60;
  uVar2 = tk_ter_tsk(*(undefined4 *)(*_DAT_301bed60 + 0x1c));
  FUN_3021f8b4(*(undefined4 *)(*piVar1 + 0x20));
  tk_def_int(0x66,0);
  tk_del_tsk(*(undefined4 *)(*piVar1 + 0x1c));
  FUN_301be954(*piVar1);
  FUN_3021fa60(*piVar1);
  *piVar1 = 0;
  return uVar2;
}


/* === Caller FUN_301bf862 @ 301bf862 (ref from 301bf910) === */

/* WARNING: Globals starting with '_' overlap smaller symbols at the same address */

int FUN_301bf862(void)

{
  int *piVar1;
  int iVar2;
  int iVar3;
  int iVar4;
  undefined4 uVar5;
  int iStack_8c;
  undefined1 auStack_88 [44];
  undefined4 uStack_5c;
  undefined4 uStack_58;
  undefined4 uStack_54;
  undefined4 uStack_50;
  int aiStack_4c [3];
  undefined4 uStack_40;
  undefined4 uStack_3c;
  undefined4 uStack_18;
  
  uVar5 = 0;
  memcpy_arm_wide(&iStack_8c,_DAT_301bf9ec,0x30);
  iVar2 = FUN_303217bc(auStack_88,0);
  if (iVar2 < 0) {
    zero_fill(aiStack_4c,0x34);
    uStack_5c = 0;
    uStack_58 = 0;
    uStack_54 = 0;
    uStack_50 = 0;
    iVar3 = FUN_303216fc(0x301bf9f4,&uStack_18,1);
    iVar2 = _DAT_301bfa04;
    if (iVar3 < 1) {
      iVar3 = _DAT_301bfa04;
    }
    else {
      uVar5 = uStack_18;
      iVar3 = 0;
    }
    iVar4 = FUN_3021f948(0x2c);
    piVar1 = _DAT_301bfa08;
    *_DAT_301bfa08 = iVar4;
    if ((iVar4 != 0) && (iVar3 == 0)) {
      zero_fill(iVar4,0x2c);
      iVar2 = *piVar1;
      *(undefined4 *)(iVar2 + 0x18) = uVar5;
      *(undefined4 *)(iVar2 + 0xc) = 0;
      iVar2 = FUN_301bf838();
      if (iVar2 == 0) {
        aiStack_4c[0] = *piVar1;
        aiStack_4c[2] = _DAT_301bfa0c;
        uStack_40 = *(undefined4 *)(aiStack_4c[0] + 0x18);
        uStack_3c = 0x400;
        aiStack_4c[1] = 1;
        iVar2 = tk_cre_tsk(aiStack_4c);
        *(int *)(*piVar1 + 0x1c) = iVar2;
        if (-1 < iVar2) {
          FUN_3021b438(0x66);
          uStack_5c = 1;
          uStack_58 = _DAT_301bfa10;
          iVar2 = tk_def_int(0x66,&uStack_5c);
          if (-1 < iVar2) {
            iStack_8c = *piVar1;
            iVar2 = FUN_3021f5bc(&iStack_8c,0,iStack_8c + 0x20);
            if (iVar2 == 0) {
              iVar2 = tk_sta_tsk(*(undefined4 *)(*piVar1 + 0x1c));
              if (iVar2 == 0) {
                return 0;
              }
              FUN_3021f8b4(*(undefined4 *)(*piVar1 + 0x20));
            }
            tk_def_int(0x66,0);
          }
          tk_del_tsk(*(undefined4 *)(*piVar1 + 0x1c));
        }
        FUN_301be954(*piVar1);
      }
      FUN_3021fa60(*piVar1);
      *piVar1 = 0;
    }
  }
  else {
    iVar2 = _DAT_301bf9f0;
  }
  return iVar2;
}


/* === Caller FUN_301fe47a @ 301fe47a (ref from 301fe48c) === */

int FUN_301fe47a(undefined4 param_1,undefined4 *param_2,undefined4 param_3,undefined4 param_4)

{
  int iVar1;
  undefined4 uStack_20;
  undefined4 uStack_1c;
  undefined4 uStack_18;
  undefined4 uStack_14;
  
  uStack_20 = *param_2;
  uStack_1c = param_2[1];
  uStack_18 = param_3;
  uStack_14 = param_4;
  iVar1 = tk_def_int(param_1,&uStack_20);
  if (iVar1 < 0) {
    iVar1 = iVar1 >> 0x10;
  }
  return iVar1;
}


/* === Caller FUN_301c4df0 @ 301c4df0 (ref from 301c4e4e) === */

/* WARNING: Globals starting with '_' overlap smaller symbols at the same address */

int FUN_301c4df0(void)

{
  undefined4 *puVar1;
  int iVar2;
  undefined4 uVar3;
  
  puVar1 = _DAT_301c5138;
  iVar2 = FUN_303217bc(0x301c513c,0);
  if ((-1 < iVar2) && (iVar2 = FUN_3021f8b4(*puVar1), -1 < iVar2)) {
    FUN_3021b438(0x23);
    tk_ter_tsk(puVar1[2]);
    tk_del_tsk(puVar1[2]);
    tk_ter_tsk(puVar1[1]);
    tk_del_tsk(puVar1[1]);
    iVar2 = _DAT_301c5144;
    tk_del_flg(*(undefined4 *)(_DAT_301c5144 + 0x1c));
    tk_del_flg(*(undefined4 *)(iVar2 + 0x20));
    tk_del_sem(*(undefined4 *)(iVar2 + 0x18));
    iVar2 = 0;
    do {
      FUN_301c5ace(iVar2);
      iVar2 = iVar2 + 1;
    } while (iVar2 < 3);
    tk_def_int(0x23,0);
    FUN_301c4dc2();
    uVar3 = FUN_3021c470();
    FUN_301c5a52(1);
    iVar2 = FUN_301c5ac6();
    if (iVar2 != 0) {
      FUN_301c5a74(0);
    }
    FUN_301c5ab6(1);
    FUN_301c5aa0(1);
    FUN_301c5a8a(1);
    FUN_301c4d78(0);
    if (iVar2 != 0) {
      FUN_301c5a74(1);
    }
    FUN_301c5a52(0);
    FUN_3021c484(uVar3);
    iVar2 = 0;
  }
  return iVar2;
}


/* === Caller FUN_301c55e2 @ 301c55e2 (ref from 301c58cc) === */

/* WARNING: Globals starting with '_' overlap smaller symbols at the same address */

int FUN_301c55e2(int *param_1)

{
  int *piVar1;
  undefined4 *puVar2;
  int iVar3;
  int iVar4;
  undefined4 uVar5;
  uint uVar6;
  int *piVar7;
  int iVar8;
  uint *puVar9;
  int *piVar10;
  undefined4 uStack_8c;
  undefined4 uStack_88;
  undefined4 uStack_84;
  undefined4 uStack_80;
  undefined4 uStack_7c;
  undefined4 *puStack_78;
  undefined4 uStack_74;
  undefined4 uStack_70;
  undefined4 uStack_6c;
  undefined4 uStack_68;
  undefined1 auStack_44 [4];
  undefined4 uStack_40;
  undefined4 uStack_3c;
  undefined1 auStack_30 [4];
  undefined4 uStack_2c;
  undefined4 uStack_28;
  undefined4 uStack_24;
  undefined4 uStack_18;
  
  uStack_18 = 0;
  uStack_8c = *_DAT_301c5940;
  uStack_88 = _DAT_301c5940[1];
  uStack_84 = _DAT_301c5940[2];
  uStack_80 = _DAT_301c5940[3];
  iVar3 = FUN_303217bc(_DAT_301c5944,0);
  piVar7 = _DAT_301c593c;
  if (-1 < iVar3) {
    return _DAT_301c5948;
  }
  iVar3 = *param_1;
  *_DAT_301c593c = iVar3;
  piVar7[1] = param_1[1];
  piVar7[4] = iVar3 + 0x200;
  piVar7[5] = iVar3 + 0x100;
  iVar3 = FUN_301c5564();
  if (iVar3 != 0) {
    return _DAT_301c5994;
  }
  piVar10 = piVar7 + 9;
  *piVar10 = (int)piVar10;
  piVar7[10] = (int)piVar10;
  uStack_2c = 0;
  uStack_28 = 0;
  uStack_24 = 0xc;
  iVar3 = tk_cre_sem(auStack_30);
  piVar7[6] = iVar3;
  if (iVar3 < 0) {
    return _DAT_301c5994;
  }
  zero_fill(_DAT_301c594c,0x150);
  iVar3 = _DAT_301c594c;
  iVar8 = 0;
  uStack_24 = 1;
  do {
    iVar4 = FUN_301c5304(_DAT_301c593c + 9,iVar8 * 0x1c + iVar3,0,piVar7[6],0);
    if (iVar4 != 0) goto LAB_301c566c;
    iVar8 = iVar8 + 1;
  } while (iVar8 < 0xc);
  zero_fill(_DAT_301c5950,0x138);
  iVar3 = 0;
  do {
    iVar8 = FUN_301c5c96(iVar3);
    if (iVar8 != 0) goto LAB_301c5698;
    iVar3 = iVar3 + 1;
  } while (iVar3 < 3);
  uStack_40 = 8;
  uStack_3c = 0xffffffff;
  iVar3 = tk_cre_flg(auStack_44);
  piVar7[8] = iVar3;
  if (-1 < iVar3) {
    uStack_3c = 0;
    iVar3 = tk_cre_flg(auStack_44);
    _DAT_301c593c[7] = iVar3;
    if (iVar3 < 0) {
      iVar3 = 0;
      do {
        FUN_301c5ace(iVar3);
        piVar7 = _DAT_301c593c;
        iVar3 = iVar3 + 1;
      } while (iVar3 < 3);
      tk_del_sem(_DAT_301c593c[6]);
      tk_del_flg(piVar7[8]);
      return _DAT_301c5994;
    }
    zero_fill(_DAT_301c5954,0x14);
    puVar2 = _DAT_301c5954;
    piVar7 = _DAT_301c593c + 0xb;
    *piVar7 = (int)_DAT_301c5954;
    iVar3 = FUN_3021f5bc(piVar7,&uStack_18,puVar2);
    if (iVar3 != 0) {
      iVar8 = 0;
      do {
        FUN_301c5ace(iVar8);
        piVar7 = _DAT_301c593c;
        iVar8 = iVar8 + 1;
      } while (iVar8 < 3);
      tk_del_sem(_DAT_301c593c[6]);
      tk_del_flg(piVar7[8]);
      tk_del_flg(piVar7[7]);
      return iVar3;
    }
    puVar2[3] = uStack_18;
    uVar5 = FUN_3021e5dc(*puVar2);
    puVar2[4] = uVar5;
    uStack_74 = 1;
    uStack_68 = 0;
    puStack_78 = puVar2;
    iVar3 = FUN_303216fc(0x301c5958,&uStack_7c,1);
    if (iVar3 < 1) {
      uStack_7c = 10;
    }
    uStack_6c = uStack_7c;
    uStack_70 = _DAT_301c5968;
    iVar3 = tk_cre_tsk(&puStack_78);
    puVar2[2] = iVar3;
    if (iVar3 < 0) {
      iVar3 = 0;
      do {
        FUN_301c5ace(iVar3);
        piVar7 = _DAT_301c593c;
        iVar3 = iVar3 + 1;
      } while (iVar3 < 3);
      tk_del_sem(_DAT_301c593c[6]);
      tk_del_flg(piVar7[8]);
      tk_del_flg(piVar7[7]);
      FUN_3021f8b4(*puVar2);
      return _DAT_301c5994;
    }
    iVar3 = FUN_303216fc(0x301c596c,&uStack_7c,1);
    if (iVar3 < 1) {
      uStack_7c = 10;
    }
    uStack_6c = uStack_7c;
    uStack_70 = _DAT_301c597c;
    iVar3 = tk_cre_tsk(&puStack_78);
    puVar2[1] = iVar3;
    if (iVar3 < 0) {
      iVar3 = 0;
      do {
        FUN_301c5ace(iVar3);
        piVar7 = _DAT_301c593c;
        iVar3 = iVar3 + 1;
      } while (iVar3 < 3);
      tk_del_sem(_DAT_301c593c[6]);
      tk_del_flg(piVar7[8]);
      tk_del_flg(piVar7[7]);
      FUN_3021f8b4(*puVar2);
      tk_del_tsk(puVar2[2]);
      return _DAT_301c5994;
    }
    iVar3 = tk_sta_tsk(puVar2[2],puVar2);
    if ((iVar3 != 0) || (iVar3 = tk_sta_tsk(puVar2[1],puVar2), iVar3 != 0)) {
LAB_301c58d4:
      FUN_301c4df0();
      return _DAT_301c5994;
    }
    iVar8 = param_1[3];
    piVar10 = param_1 + 4 + param_1[2] * 6;
    piVar7 = param_1 + 4;
    iVar3 = param_1[2];
    do {
      piVar1 = _DAT_301c593c;
      if (iVar3 < 1) goto LAB_301c586a;
      iVar4 = FUN_301c4f0e(piVar7);
      piVar7 = piVar7 + 6;
      iVar3 = iVar3 + -1;
    } while (iVar4 == 0);
    goto LAB_301c585c;
  }
  iVar3 = 0;
  do {
    FUN_301c5ace(iVar3);
    iVar3 = iVar3 + 1;
  } while (iVar3 < 3);
LAB_301c566c:
  tk_del_sem(piVar7[6]);
  return _DAT_301c5994;
LAB_301c5698:
  while (iVar3 = iVar3 + -1, -1 < iVar3) {
    FUN_301c5ace(iVar3);
  }
  goto LAB_301c566c;
  while( true ) {
    if ((*piVar10 < 0x1c) && (piVar10[1] < 3)) {
      FUN_301c5ae0(*piVar10 * 4 + *piVar1 + 0x60,piVar10 + 1,4);
      iVar3 = 0;
    }
    else {
      iVar3 = -1;
    }
    iVar8 = iVar8 + -1;
    piVar10 = piVar10 + 2;
    if (iVar3 != 0) break;
LAB_301c586a:
    if (iVar8 < 1) {
      if (*_DAT_301c5984 == 0) {
        *_DAT_301c5984 = _DAT_301c5988;
      }
      *_DAT_301c598c = 3;
      puVar9 = _DAT_301c5990;
      uVar6 = *_DAT_301c5990;
      *_DAT_301c5990 = uVar6 & 0xfffffffb;
      *puVar9 = uVar6 & 0xfffffffa;
      _DAT_301c5990[2] = 0xa00;
      _DAT_301c5990[-7] = _DAT_301c5990[-7] | 4;
      uVar6 = *puVar9;
      *puVar9 = uVar6 | 1;
      *puVar9 = uVar6 | 5;
      puVar9 = _DAT_301c5990 + -8;
      while ((int)(*puVar9 << 0x1e) < 0) {
        FUN_30312a4c(1);
      }
      piVar1[3] = 0;
      iVar3 = tk_def_int(0x23,&uStack_8c);
      if (iVar3 == 0) {
        FUN_3021b3d8(0x23,0);
        return 0;
      }
      goto LAB_301c58d4;
    }
  }
LAB_301c585c:
  FUN_301c4df0();
  return _DAT_301c5980;
}


/* === Caller FUN_30067efc @ 30067efc (ref from 30067f3c) === */

/* WARNING: Globals starting with '_' overlap smaller symbols at the same address */

int FUN_30067efc(undefined4 param_1,undefined4 param_2,undefined4 param_3,undefined4 param_4)

{
  undefined4 *puVar1;
  int iVar2;
  int iVar3;
  int iVar4;
  undefined4 uVar5;
  int iVar6;
  int iVar7;
  
  iVar2 = FUN_303217bc(0x300682f4,0,param_3,param_4,param_4);
  puVar1 = _DAT_30068300;
  iVar7 = _DAT_300682fc;
  if (iVar2 < 0) {
    iVar3 = 0x2a0000;
LAB_30067f64:
    if (iVar2 + iVar3 == 0) {
    }
    else {
      iVar2 = iVar7;
    }
  }
  else {
    iVar2 = FUN_3021f8b4(*(undefined4 *)(_DAT_30068300[3] + 8));
    if (iVar2 < 0) {
      iVar3 = 0x410000;
      goto LAB_30067f64;
    }
    FUN_3021b438(0x37);
    FUN_3021b468(0x37);
    FUN_3021b3a0(0x37,1);
    *_DAT_30068304 = 7;
    tk_def_int(0x37,0);
    tk_ter_tsk(*(undefined4 *)puVar1[3]);
    tk_del_tsk(*(undefined4 *)puVar1[3]);
    tk_del_flg(*puVar1);
    FUN_3021fa60(puVar1[3]);
    iVar2 = 0;
  }
  iVar3 = FUN_303217bc(0x30068308,0);
  puVar1 = _DAT_30068300;
  if (iVar3 < 0) {
    iVar4 = 0x2a0000;
LAB_30067fd2:
    if (iVar3 + iVar4 == 0) {
    }
    else {
      iVar3 = iVar7;
    }
  }
  else {
    iVar3 = FUN_3021f8b4(*(undefined4 *)(_DAT_30068300[4] + 8));
    if (iVar3 < 0) {
      iVar4 = 0x410000;
      goto LAB_30067fd2;
    }
    FUN_3021b438(0x36);
    FUN_3021b468(0x36);
    FUN_3021b3a0(0x36,1);
    *_DAT_30068310 = 0x1f;
    tk_def_int(0x36,0);
    tk_ter_tsk(*(undefined4 *)puVar1[4]);
    tk_del_tsk(*(undefined4 *)puVar1[4]);
    tk_del_flg(puVar1[1]);
    FUN_3021fa60(puVar1[4]);
    iVar3 = 0;
  }
  iVar4 = FUN_303217bc(0x30068314,0);
  puVar1 = _DAT_30068300;
  if (iVar4 < 0) {
    iVar6 = 0x2a0000;
  }
  else {
    iVar4 = FUN_3021f8b4(*(undefined4 *)(_DAT_30068300[5] + 8));
    if (-1 < iVar4) {
      FUN_3021b438(0x68);
      FUN_3021b468(0x68);
      FUN_3021b3a0(0x68,1);
      *_DAT_3006831c = 0x101;
      tk_def_int(0x68,0);
      tk_ter_tsk(*(undefined4 *)puVar1[5]);
      tk_del_tsk(*(undefined4 *)puVar1[5]);
      tk_del_flg(puVar1[2]);
      FUN_3021fa60(puVar1[5]);
      iVar4 = 0;
      goto LAB_30068048;
    }
    iVar6 = 0x410000;
  }
  if (iVar4 + iVar6 != 0) {
    iVar4 = iVar7;
  }
LAB_30068048:
  if (((iVar2 != -0x50000) && (iVar3 != -0x50000)) && (iVar4 != -0x50000)) {
    if (((iVar2 == -0x410000) || (iVar3 == -0x410000)) || (iVar4 == -0x410000)) {
      iVar7 = _DAT_30068320;
    }
    else if (((iVar2 == 0) || (iVar3 == 0)) || (iVar4 == 0)) {
      iVar7 = 0;
      FUN_30083ebe();
      FUN_30171504();
      FUN_30170468();
      uVar5 = FUN_3021c470();
      FUN_3021b9c4(0x11);
      FUN_3021bbe8(0xb);
      FUN_3021c174(0xb);
      FUN_3021c484(uVar5);
    }
    else {
      iVar7 = _DAT_30068324;
    }
  }
  return iVar7;
}


/* === Caller FUN_300680b0 @ 300680b0 (ref from 30068194) === */

/* WARNING: Globals starting with '_' overlap smaller symbols at the same address */

undefined4 * FUN_300680b0(void)

{
  undefined4 *puVar1;
  int iVar2;
  undefined4 uVar3;
  int *piVar4;
  undefined4 *puVar5;
  int iVar6;
  undefined4 *puVar7;
  bool bVar8;
  bool bVar9;
  undefined4 uStack_128;
  undefined4 uStack_124;
  undefined4 uStack_120;
  undefined4 uStack_11c;
  undefined4 uStack_110;
  undefined4 uStack_10c;
  undefined4 uStack_100;
  undefined4 uStack_fc;
  int aiStack_f0 [3];
  undefined4 uStack_e4;
  undefined4 uStack_e0;
  int aiStack_bc [3];
  undefined4 uStack_b0;
  undefined4 uStack_ac;
  int aiStack_88 [3];
  undefined4 uStack_7c;
  undefined4 uStack_78;
  undefined1 auStack_54 [4];
  undefined4 uStack_50;
  undefined1 auStack_40 [4];
  undefined4 uStack_3c;
  undefined1 auStack_2c [4];
  undefined4 uStack_28;
  undefined4 uStack_18;
  
  iVar6 = 0;
  iVar2 = FUN_303216fc(0x30068328,&uStack_18,1);
  puVar1 = _DAT_300682fc;
  if (iVar2 < 1) {
    puVar5 = _DAT_300682fc;
  }
  else {
    uStack_124 = uStack_18;
    puVar5 = (undefined4 *)0x0;
  }
  iVar2 = FUN_303216fc(0x30068338,&uStack_18,1);
  if (iVar2 < 1) {
    puVar5 = puVar1;
  }
  else {
    uStack_128 = uStack_18;
  }
  iVar2 = FUN_303216fc(0x30068348,&uStack_18,1);
  if (iVar2 < 1) {
    puVar5 = puVar1;
  }
  else if (-1 < (int)puVar5) {
    FUN_30083e84();
    FUN_301714b8();
    FUN_3017042e();
    uVar3 = FUN_3021c470();
    FUN_3021c174(0xb);
    FUN_3021b7f8(0x11);
    FUN_3021bd4c(0xb);
    FUN_3021c098(0xb);
    FUN_3021c484(uVar3);
    iVar2 = FUN_303217bc(0x300682f4,0);
    bVar8 = iVar2 < 0;
    do {
      if (!bVar8) {
        return _DAT_30068484;
      }
      zero_fill(auStack_40,0x14);
      uStack_28 = 8;
      uVar3 = tk_cre_flg(auStack_2c);
      puVar5 = _DAT_30068300;
      *_DAT_30068300 = uVar3;
      iVar2 = FUN_3021f948(0x1c);
      puVar5[3] = iVar2;
      if (iVar2 == 0) {
LAB_300681c8:
        iVar6 = -1;
      }
      else {
        zero_fill(iVar2,0x1c);
        iVar2 = puVar5[3];
        *(undefined4 *)(iVar2 + 4) = uStack_124;
        puVar5[6] = iVar2;
        iVar2 = FUN_3021f5bc(puVar5 + 6,0,iVar2 + 8);
        if (iVar2 != 0) goto LAB_300681c8;
        uStack_100 = 1;
        uStack_fc = _DAT_30068358;
        iVar2 = tk_def_int(0x37,&uStack_100);
        if (iVar2 < 0) goto LAB_300681c8;
        aiStack_88[0] = puVar5[3];
        aiStack_88[1] = 1;
        aiStack_88[2] = _DAT_3006835c;
        uStack_7c = *(undefined4 *)(aiStack_88[0] + 4);
        uStack_78 = 0x800;
        iVar2 = tk_cre_tsk(aiStack_88);
        *(int *)puVar5[3] = iVar2;
        if ((iVar2 < 0) || (iVar2 = tk_sta_tsk(), iVar2 < 0)) goto LAB_300681c8;
      }
      iVar2 = FUN_303217bc(0x30068308,0);
      bVar9 = iVar2 < 0;
      while (puVar7 = puVar5, bVar8 = false, bVar9) {
        zero_fill(auStack_40,0x14);
        uStack_3c = 8;
        uVar3 = tk_cre_flg(auStack_40);
        puVar7[1] = uVar3;
        iVar2 = FUN_3021f948(0x1c);
        puVar7[4] = iVar2;
        if (iVar2 == 0) {
LAB_30068266:
          iVar6 = iVar6 + -1;
        }
        else {
          zero_fill(iVar2,0x1c);
          iVar2 = puVar7[4];
          *(undefined4 *)(iVar2 + 4) = uStack_128;
          piVar4 = _DAT_30068300 + 0x12;
          *piVar4 = iVar2;
          iVar2 = FUN_3021f5bc(piVar4,0,iVar2 + 8);
          if (iVar2 != 0) {
            iVar6 = iVar6 + -1;
          }
          if (-1 < iVar6) {
            uStack_10c = _DAT_30068360;
            uStack_110 = 1;
            iVar2 = tk_def_int(0x36,&uStack_110);
            if ((-1 < iVar2) || (iVar6 = iVar6 + -1, -1 < iVar6)) {
              aiStack_bc[0] = puVar7[4];
              aiStack_bc[1] = 1;
              aiStack_bc[2] = _DAT_30068364;
              uStack_b0 = *(undefined4 *)(aiStack_bc[0] + 4);
              uStack_ac = 0x800;
              iVar2 = tk_cre_tsk(aiStack_bc);
              *(int *)puVar7[4] = iVar2;
              if (((-1 < iVar2) || (iVar6 = iVar6 + -1, -1 < iVar6)) &&
                 (iVar2 = tk_sta_tsk(), iVar2 < 0)) goto LAB_30068266;
            }
          }
        }
        puVar5 = (undefined4 *)FUN_303217bc(0x30068314,0);
        bVar9 = false;
        if ((int)puVar5 < 0) {
          zero_fill(auStack_54,0x14);
          uStack_50 = 8;
          uVar3 = tk_cre_flg(auStack_54);
          puVar7[2] = uVar3;
          iVar2 = FUN_3021f948(0x1c);
          puVar7[5] = iVar2;
          if (iVar2 != 0) {
            zero_fill(iVar2,0x1c);
            iVar2 = puVar7[5];
            *(undefined4 *)(iVar2 + 4) = uStack_18;
            piVar4 = _DAT_30068300 + 0x1e;
            *piVar4 = iVar2;
            iVar2 = FUN_3021f5bc(piVar4,0,iVar2 + 8);
            if (iVar2 != 0) {
              iVar6 = iVar6 + -1;
            }
            if (iVar6 < 0) goto LAB_30068382;
            uStack_11c = _DAT_30068368;
            uStack_120 = 1;
            iVar2 = tk_def_int(0x68,&uStack_120);
            if ((iVar2 < 0) && (iVar6 = iVar6 + -1, iVar6 < 0)) goto LAB_30068382;
            aiStack_f0[0] = puVar7[5];
            aiStack_f0[1] = 1;
            aiStack_f0[2] = _DAT_3006836c;
            uStack_e4 = *(undefined4 *)(aiStack_f0[0] + 4);
            uStack_e0 = 0x800;
            iVar2 = tk_cre_tsk(aiStack_f0);
            *(int *)puVar7[5] = iVar2;
            if ((iVar2 < 0) && (iVar6 = iVar6 + -1, iVar6 < 0)) goto LAB_30068382;
            puVar5 = (undefined4 *)tk_sta_tsk();
            if (-1 < (int)puVar5) goto LAB_3006840e;
          }
          if (-1 < iVar6 + -1) {
LAB_3006840e:
            FUN_3021b3a0(0x37,0);
            FUN_3021b468(0x37);
            FUN_3021b3d8(0x37,0);
            *_DAT_30068488 = 7;
            FUN_3021b3a0(0x36,0);
            FUN_3021b468(0x36);
            FUN_3021b3d8(0x36,0);
            *_DAT_3006848c = 0x1f;
            FUN_3021b3a0(0x68,0);
            FUN_3021b468(0x68);
            FUN_3021b3d8(0x68,0);
            *_DAT_30068490 = 0x101;
            return puVar5;
          }
LAB_30068382:
          tk_ter_tsk(*(undefined4 *)puVar7[3]);
          tk_ter_tsk(*(undefined4 *)puVar7[4]);
          tk_ter_tsk(*(undefined4 *)puVar7[5]);
          tk_del_tsk(*(undefined4 *)puVar7[3]);
          tk_del_tsk(*(undefined4 *)puVar7[4]);
          tk_del_tsk(*(undefined4 *)puVar7[5]);
          tk_def_int(0x37,0);
          tk_def_int(0x36,0);
          tk_def_int(0x68,0);
          FUN_3021f8b4(*(undefined4 *)(puVar7[3] + 8));
          FUN_3021f8b4(*(undefined4 *)(puVar7[4] + 8));
          FUN_3021f8b4(*(undefined4 *)(puVar7[5] + 8));
          FUN_3021fa60(puVar7[3]);
          FUN_3021fa60(puVar7[4]);
          FUN_3021fa60(puVar7[5]);
          tk_del_flg(*puVar7);
          tk_del_flg(puVar7[1]);
          tk_del_flg(puVar7[2]);
          return puVar1;
        }
      }
    } while( true );
  }
  return puVar5;
}


/* === Caller FUN_30133f72 @ 30133f72 (ref from 30133f84) === */

/* WARNING: Globals starting with '_' overlap smaller symbols at the same address */

undefined8 FUN_30133f72(undefined4 param_1,undefined4 param_2,undefined4 param_3,undefined4 param_4)

{
  undefined4 uStack_18;
  undefined4 uStack_14;
  undefined4 uStack_10;
  undefined4 uStack_c;
  
  uStack_18 = param_1;
  uStack_14 = param_2;
  uStack_10 = param_3;
  uStack_c = param_4;
  FUN_3017d372();
  uStack_18 = 1;
  uStack_14 = _DAT_30134190;
  tk_def_int(0x52,&uStack_18);
  return CONCAT44(uStack_14,uStack_18);
}


/* === Caller FUN_300b503c @ 300b503c (ref from 300b507c) === */

undefined8
FUN_300b503c(undefined4 param_1,undefined4 *param_2,undefined4 param_3,undefined4 param_4)

{
  undefined4 uVar1;
  undefined4 uStack_20;
  undefined4 *puStack_1c;
  undefined4 *puStack_18;
  undefined4 uStack_14;
  
  uStack_20 = param_1;
  puStack_1c = param_2;
  puStack_18 = (undefined4 *)param_3;
  uStack_14 = param_4;
  uVar1 = FUN_3021b4f8(*param_2);
  uStack_20 = uRam300b514c;
  puStack_1c = (undefined4 *)uRam300b5150;
  uStack_14 = *puRam300b5124;
  puStack_18 = param_2;
  tk_def_int(uVar1,&uStack_20);
  return CONCAT44(puStack_1c,uStack_20);
}


/* === Caller FUN_300b5084 @ 300b5084 (ref from 300b50a4) === */

void FUN_300b5084(undefined4 param_1,undefined4 *param_2)

{
  undefined4 uVar1;
  
  uVar1 = FUN_3021b4f8(*param_2);
  tk_def_int(uVar1,0);
  return;
}


/* Total unique tk_def_int callers: 18 */
