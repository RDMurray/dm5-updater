/* Auto-extracted by AnalyzeDM5Peripherals.java from DM5v151.gpr */

/* === recovered_30084f40 @ 30084f40 (size=212) === */

void recovered_30084f40(int param_1)

{
  int *piVar1;
  uint uVar2;
  int iVar3;
  
  piVar1 = (int *)(param_1 + 0x440);
  coproc_moveto_Domain_Access_Control(uRam3008507c);
  *piRam30085080 = (int)piVar1;
  param_1 = param_1 + 0x444;
  uVar2 = 0;
  do {
    if (uVar2 < 0x80000000) {
      if ((int)uVar2 < 1) {
        param_1 = param_1 + 0x400;
        iVar3 = param_1;
      }
      else {
        iVar3 = 0;
      }
    }
    else {
      iVar3 = 0;
    }
    *piVar1 = iVar3;
    piVar1 = piVar1 + 1;
    uVar2 = uVar2 + 1;
  } while (uVar2 != 1);
  (*pcRam30085084)();
  do {
                    /* WARNING: Do nothing block with infinite loop */
  } while( true );
}


/* === sdram_reset_vector_target @ 300000e0 (size=336) === */

/* Reset vector literal at file offset 0x1020 */

void sdram_reset_vector_target(void)

{
  int iVar1;
  undefined4 uVar2;
  
  (*pcRam3000023c)(uRam30000230,uRam30000234,uRam30000238);
  (*pcRam3000023c)(uRam30000240,uRam30000244,uRam30000248);
  (*pcRam30000254)(uRam3000024c,uRam30000250);
  iVar1 = (uRam30000258 & 0xfff00000) + 0x100000;
  *piRam3000025c = iVar1;
  uVar2 = (*pcRam3000023c)(uRam30000260,iVar1,0x4000);
  (*pcRam3000023c)(uRam30000264,uVar2,0x400);
  (*pcRam3000026c)(*piRam3000025c,*piRam3000025c + 0x4000);
  (*pcRam30000274)(*piRam3000025c + 0x4400,0,*piRam3000025c,uRam30000244);
  iVar1 = *piRam3000025c;
  *piRam30000268 = iVar1 + 0x100000;
  (*pcRam30000280)(iVar1,iVar1);
  *piRam30000270 = iRam30000284 + -1;
  (*pcRam30000290)(*piRam3000025c,0);
  (*pcRam3000029c)(*piRam30000268,*piRam30000270);
                    /* WARNING: Could not recover jumptable at 0x3000022c. Too many branches */
                    /* WARNING: Treating indirect jump as call */
  (*pcRam300002a0)();
  return;
}


/* === irq_vector_dispatch @ 30000044 (size=136) === */

/* SDRAM vector slot branches here */

void irq_vector_dispatch(void)

{
  uint uVar1;
  uint uVar2;
  
  uVar2 = 0;
  uVar1 = *puRam300000cc;
  if (uVar1 == 0) {
    uVar2 = 0;
    uVar1 = *puRam300000d0;
    if (uVar1 == 0) {
      uVar2 = 0;
      uVar1 = *puRam300000d4;
      if (uVar1 == 0) goto LAB_300000ac;
    }
  }
  do {
    if ((uVar1 & 1) != 0) {
                    /* WARNING: Could not recover jumptable at 0x300000c8. Too many branches */
                    /* WARNING: Treating indirect jump as call */
      (*pcRam30000040)();
      return;
    }
    uVar1 = uVar1 >> 1;
    uVar2 = uVar2 + 1;
  } while ((uVar2 & 0x1f) != 0);
LAB_300000ac:
  *piRam300000d8 = *piRam300000d8 + 1;
  return;
}


/* === FUN_30007ae4 @ 30007ae4 (size=44) === */

/* WARNING: Globals starting with '_' overlap smaller symbols at the same address */

void FUN_30007ae4(int param_1)

{
  int iVar1;
  int iVar2;
  
  iVar1 = strlen_thumb(param_1);
  FUN_3015ca36(*_DAT_30007e50,0x20);
  for (iVar2 = 0; iVar2 < iVar1; iVar2 = iVar2 + 1) {
    FUN_3015ca36(*_DAT_30007e50,*(undefined1 *)(param_1 + iVar2));
  }
  return;
}


/* === FUN_301324e6 @ 301324e6 (size=8) === */

/* WARNING: Globals starting with '_' overlap smaller symbols at the same address */

undefined2 FUN_301324e6(void)

{
  return *_DAT_301325e0;
}


/* === svc_exception_entry @ 300a1ffc (size=52) === */

/* WARNING: Removing unreachable block (ram,0x300a200c) */
/* WARNING: Removing unreachable block (ram,0x300a2010) */
/* SDRAM SVC-vector target extracts the service immediate from the instruction */

void svc_exception_entry(void)

{
  uint uVar1;
  int unaff_lr;
  
  uVar1 = *(uint *)(unaff_lr + -4) & 0xffffff;
  if (((uVar1 < 4) || (0x1b < uVar1)) || (*(int *)(*piRam300a20c0 + uVar1 * 4) == 0)) {
    return;
  }
  return;
}


/* === FUN_300a2030 @ 300a2030 (size=24) === */

void FUN_300a2030(void)

{
  if (*(int *)(*piRam300a20c0 + 8) == 0) {
    return;
  }
  return;
}


/* === mmcDriverInit @ 3003605c (size=142) === */

/* WARNING: Globals starting with '_' overlap smaller symbols at the same address */
/* Called directly after its diagnostic in setup_update_filesystem */

int mmcDriverInit(void)

{
  undefined4 uVar1;
  int iVar2;
  int iVar3;
  int iVar4;
  
  iVar2 = 0;
  while( true ) {
    if (1 < iVar2) {
      iVar2 = FUN_301aa568();
      if (iVar2 == 0) {
        *(undefined1 *)(_DAT_30036458 + -4) = 1;
        for (iVar3 = 0; iVar4 = _DAT_30036458, iVar3 < 2; iVar3 = iVar3 + 1) {
          *(undefined4 *)(_DAT_30036458 + -0x1c + iVar3 * 4) = 0;
          *(undefined1 *)(iVar4 + -0x14 + iVar3) = 0;
          for (iVar4 = 0; iVar4 < 2; iVar4 = iVar4 + 1) {
            *(undefined1 *)(iVar3 * 2 + _DAT_30036458 + -8 + iVar4) = 0;
          }
        }
        for (iVar3 = 0; iVar3 < 2; iVar3 = iVar3 + 1) {
          *(undefined4 *)(_DAT_30036458 + -0x10 + iVar3 * 4) = 0;
        }
        FUN_301325e4(_DAT_3003645c,0x200);
      }
      return iVar2;
    }
    uVar1 = FUN_301fe140(_DAT_30036454);
    iVar3 = _DAT_30036458;
    *(undefined4 *)(_DAT_30036458 + iVar2 * 4) = uVar1;
    if (*(int *)(iVar3 + iVar2 * 4) < 0) break;
    iVar2 = iVar2 + 1;
  }
  return 1;
}


/* === mmcDriverFileIf @ 300361e2 (size=1054) === */

/* WARNING: Function: __ARM_common_switch8 replaced with injection: switch8_r3 */
/* WARNING (jumptable): Removing unreachable block (ram,0x3003624a) */
/* WARNING: Removing unreachable block (ram,0x3003624a) */
/* WARNING: Globals starting with '_' overlap smaller symbols at the same address */
/* Called with storage request structure after the matching diagnostic */

int mmcDriverFileIf(byte *param_1)

{
  byte bVar1;
  uint uVar2;
  char cVar3;
  int iVar4;
  uint uVar5;
  uint uVar6;
  uint uVar7;
  undefined4 uStack_34;
  undefined4 uStack_30;
  undefined4 uStack_2c;
  int iStack_28;
  uint uStack_24;
  int iStack_20;
  int iStack_1c;
  byte *pbStack_18;
  
  iStack_1c = _DAT_30036460;
  iStack_20 = 1;
  uVar6 = *(uint *)(param_1 + 4);
  bVar1 = param_1[1];
  uVar5 = (uint)bVar1;
  uVar7 = (uint)*param_1;
  pbStack_18 = param_1;
  FUN_301fe1a4(*(undefined4 *)(_DAT_30036458 + (uVar6 - 1) * 4));
  if (uVar7 != 0) {
    for (uStack_24 = 0; (uStack_24 < 2 && (*(byte *)(_DAT_30036458 + -0x14 + uStack_24) != uVar5));
        uStack_24 = uStack_24 + 1) {
    }
    if ((uStack_24 == 2) || (2 < uVar6)) {
      FUN_301fe18a(*(undefined4 *)(_DAT_30036458 + (uVar6 - 1) * 4));
      return _DAT_30036464;
    }
  }
                    /* WARNING: Switch is manually overridden */
  uVar2 = uVar7;
  if (BYTE_ARRAY_3003624e[0] <= uVar7) {
    uVar2 = (uint)BYTE_ARRAY_3003624e[0];
  }
  switch((uint)BYTE_ARRAY_3003624e[uVar2 + 1] * 2) {
  case 10:
    cVar3 = '\0';
    for (uStack_24 = 0; uStack_24 < 2; uStack_24 = uStack_24 + 1) {
      if (*(char *)(_DAT_30036458 + -0x14 + uStack_24) != '\0') {
        if (*(byte *)(_DAT_30036458 + -0x14 + uStack_24) == uVar5) {
          uStack_24 = 3;
          break;
        }
        cVar3 = cVar3 + '\x01';
      }
    }
    if (uStack_24 == 2) {
      *(byte *)(_DAT_30036458 + (uVar5 - 0x15)) = bVar1;
      *(undefined4 *)(_DAT_30036458 + -0x1c + (uVar5 - 1) * 4) = *(undefined4 *)(pbStack_18 + 8);
      if (cVar3 == '\0') {
        FUN_301aaf02(_DAT_30036468);
        iVar4 = FUN_301aa5d0();
        if (iVar4 == 0) {
          iStack_1c = 0;
        }
      }
      else {
        for (uStack_24 = 0; uStack_24 < 2; uStack_24 = uStack_24 + 1) {
          if (*(int *)(_DAT_30036458 + -0x10 + uStack_24 * 4) != 0) {
            (**(code **)(_DAT_30036458 + -0x1c + (uVar5 - 1) * 4))
                      ((int)(char)bVar1,*(undefined4 *)(_DAT_30036458 + -0x10 + uStack_24 * 4),1);
          }
        }
        iStack_1c = 0;
      }
    }
    else {
      iStack_1c = _DAT_30036464;
    }
    break;
  case 0xb6:
    cVar3 = '\0';
    iStack_28 = 0;
    for (uStack_24 = 0; uStack_24 < 2; uStack_24 = uStack_24 + 1) {
      if (*(char *)(_DAT_30036458 + -0x14 + uStack_24) == '\0') {
        iStack_28 = iStack_28 + 1;
      }
      else if (*(byte *)(_DAT_30036458 + -0x14 + uStack_24) == uVar5) {
        *(undefined1 *)(_DAT_30036458 + -0x14 + uStack_24) = 0;
        iVar4 = _DAT_30036458;
        *(undefined4 *)(_DAT_30036458 + -0x1c + uStack_24 * 4) = 0;
        *(undefined1 *)(iVar4 + -8 + (uVar5 - 1) * 2) = 0;
        *(undefined1 *)((uVar5 - 1) * 2 + iVar4 + -8 + 1) = 0;
      }
      else {
        iStack_28 = iStack_28 + 1;
        cVar3 = cVar3 + '\x01';
      }
    }
    if (iStack_28 == 2) {
      iStack_1c = _DAT_30036464;
    }
    else if (cVar3 == '\0') {
      FUN_301aaf02(0);
      iStack_20 = FUN_301aa5ec();
      if (iStack_20 == 0) {
        iStack_1c = 0;
      }
    }
    else {
      iStack_1c = 0;
    }
    break;
  case 0x148:
    uStack_24 = 0;
    while ((uStack_24 < 2 && (*(char *)(uStack_24 * 2 + _DAT_30036458 + (uVar6 - 9)) != '\x01'))) {
      uStack_24 = uStack_24 + 1;
    }
    if (uStack_24 == 2) {
      iStack_20 = FUN_301aab9c(uVar6);
      if (iStack_20 == 0) {
        *(undefined1 *)((uVar5 - 1) * 2 + _DAT_30036458 + (uVar6 - 9)) = 1;
        iStack_1c = 0;
      }
    }
    else {
      *(undefined1 *)((uVar5 - 1) * 2 + _DAT_30036458 + (uVar6 - 9)) = 1;
      iStack_1c = 0;
    }
    if ((((*(char *)(_DAT_30036458 + -4) != '\0') && (iStack_1c == 0)) && (uVar5 == 1)) &&
       (uVar6 == 2)) {
      uStack_34 = _DAT_3003645c;
      uStack_30 = 1;
      uStack_2c = 0;
      iStack_20 = FUN_301aacaa(2,&uStack_34);
      if (iStack_20 == 0) {
        FUN_3003611a(_DAT_3003645c,_DAT_30036458 + 8);
        *(undefined1 *)(_DAT_30036458 + -4) = 0;
      }
    }
    break;
  case 0x1e8:
    iStack_1c = _DAT_30036628;
    break;
  case 0x1ea:
    bVar1 = pbStack_18[8];
    if (bVar1 == 1) {
      iVar4 = FUN_301ab6ac(uVar6,*(undefined4 *)(pbStack_18 + 0xc));
      if (iVar4 == 0) {
        pbStack_18[0x10] = 8;
        pbStack_18[0x11] = 0;
        pbStack_18[0x12] = 0;
        pbStack_18[0x13] = 0;
        iStack_1c = 0;
      }
    }
    else if (bVar1 == 4) {
      iStack_1c = 0;
    }
    else if (bVar1 == 5) {
      iStack_1c = 0;
      pbStack_18[0x10] = 1;
      pbStack_18[0x11] = 0;
      pbStack_18[0x12] = 0;
      pbStack_18[0x13] = 0;
      if (uVar6 == 1) {
        **(undefined1 **)(pbStack_18 + 0xc) = 3;
      }
      else if (uVar6 == 2) {
        **(undefined1 **)(pbStack_18 + 0xc) = 1;
      }
      else {
        pbStack_18[0x10] = 0;
        pbStack_18[0x11] = 0;
        pbStack_18[0x12] = 0;
        pbStack_18[0x13] = 0;
        iStack_1c = -1;
      }
    }
    else if (bVar1 == 7) {
      iVar4 = FUN_301ab6d8(uVar6,*(undefined4 *)(pbStack_18 + 0xc));
      if (iVar4 == 0) {
        pbStack_18[0x10] = 1;
        pbStack_18[0x11] = 0;
        pbStack_18[0x12] = 0;
        pbStack_18[0x13] = 0;
        iStack_1c = 0;
      }
    }
    else {
      iStack_1c = _DAT_30036628;
    }
    break;
  case 0x1ec:
    if (*(char *)((uVar5 - 1) * 2 + _DAT_30036624 + (uVar6 - 1)) == '\x01') {
      if (*(char *)((uVar5 & 1) * 2 + _DAT_30036624 + (uVar6 - 1)) == '\x01') {
        iStack_1c = 0;
        *(undefined1 *)((uVar5 - 1) * 2 + _DAT_30036624 + (uVar6 - 1)) = 0;
      }
      else {
        iStack_20 = FUN_301aac7e(uVar6);
        if (iStack_20 == 0) {
          *(undefined1 *)((uVar5 - 1) * 2 + _DAT_30036624 + (uVar6 - 1)) = 0;
          iStack_1c = 0;
        }
      }
    }
    else {
      iStack_1c = 0;
    }
    break;
  case 0x1ee:
    goto LAB_300364c4;
  case 0x1f0:
LAB_300364c4:
    if (*(int *)(pbStack_18 + 0xc) == 0) {
      iStack_1c = _DAT_30036628;
    }
    else if (uVar7 == 2) {
      if ((uVar5 == 1) && (uVar6 == 2)) {
        if (*(int *)(pbStack_18 + 0x10) == 0) {
          iStack_20 = *(int *)(pbStack_18 + 0x10);
          memcpy_arm_aligned(*(undefined4 *)(pbStack_18 + 8),_DAT_3003662c,0x200);
        }
        else {
          *(int *)(pbStack_18 + 0x10) =
               *(int *)(pbStack_18 + 0x10) + -1 + *(int *)(_DAT_30036624 + 0x10);
          iStack_20 = FUN_301aacaa(2,pbStack_18 + 8);
        }
      }
      else {
        iStack_20 = FUN_301aacaa(uVar6,pbStack_18 + 8);
      }
      if (iStack_20 == 0) {
        iStack_1c = iStack_20;
      }
    }
    else {
      if ((uVar5 == 1) && (uVar6 == 2)) {
        if (*(int *)(pbStack_18 + 0x10) == 0) {
          iStack_20 = 0;
        }
        else {
          *(int *)(pbStack_18 + 0x10) =
               *(int *)(pbStack_18 + 0x10) + -1 + *(int *)(_DAT_30036624 + 0x10);
          iStack_20 = FUN_301aad82(2,pbStack_18 + 8);
        }
      }
      else {
        iStack_20 = FUN_301aad82(uVar6,pbStack_18 + 8);
      }
      if (iStack_20 == 0) {
        iStack_1c = iStack_20;
      }
    }
  }
  FUN_301fe18a(*(undefined4 *)(_DAT_30036624 + 8 + (uVar6 - 1) * 4));
  return iStack_1c;
}


/* === switch_translation_table @ 300b525c (size=44) === */

/* CP15 TTBR and context ID writes */

undefined8 switch_translation_table(undefined4 param_1,uint param_2)

{
  uint uVar1;
  
  if (param_2 == 0) {
    param_2 = coproc_movefrom_Translation_table_base_1();
    param_1 = 0;
  }
  coproc_moveto_Data_Synchronization(0);
  uVar1 = coproc_movefrom_Translation_table_base_0();
  param_2 = param_2 | uVar1 & 0x1f;
  coproc_moveto_Translation_table_base_0(param_2);
  coproc_moveto_Context_ID(param_1);
  return CONCAT44(param_2,param_1);
}


/* === FUN_3012c7d8 @ 3012c7d8 (size=444) === */

undefined4
FUN_3012c7d8(int param_1,undefined4 *param_2,undefined4 param_3,int param_4,undefined4 param_5,
            undefined4 param_6,undefined4 param_7,int param_8,int param_9,int param_10,int param_11)

{
  undefined4 uVar1;
  int iVar2;
  undefined4 uVar3;
  uint uVar4;
  
  *(undefined4 *)(param_1 + 0xc) = *param_2;
  *(undefined4 *)(param_1 + 0x10) = param_2[1];
  *(undefined4 *)(param_1 + 0x20) = param_2[2];
  *(char *)(param_1 + 0x34) = (char)param_2[3] + -1;
  *(int *)(param_1 + 0x28) = param_10;
  *(int *)(param_1 + 0x2c) = param_8;
  if ((param_2[1] & 0x40) != 0) {
    FUN_301364ac(param_1 + 0x18,param_2 + 10,8,param_4,param_4);
  }
  if ((param_2[1] & 0x10) == 0) {
    uVar1 = FUN_3009f830();
  }
  else {
    uVar1 = param_2[9];
  }
  *(undefined4 *)(param_1 + 0x24) = uVar1;
  if (param_10 < 1) {
    param_11 = param_2[6];
  }
  else {
    param_11 = param_11 + param_10;
  }
  *(int *)(param_1 + 0xbc) = param_11;
  iVar2 = param_9 + param_8 + -8;
  *(int *)(param_1 + 0xc0) = iVar2;
  FUN_301325e4(iVar2,8);
  iVar2 = FUN_300b09c8(*(undefined4 *)(param_1 + 0x10));
  *(int *)(param_1 + 0xc0) = *(int *)(param_1 + 0xc0) - iVar2;
  *(undefined4 *)(param_1 + 200) = param_5;
  *(undefined4 *)(param_1 + 0xcc) = *(undefined4 *)(param_4 + 8);
  iVar2 = FUN_300a20c4();
  uVar4 = iVar2 + 7U & 0xfffffff8;
  if (param_10 < 1) {
    if ((param_2[1] & 4) == 0) {
      *(uint *)(param_1 + 0xc0) = *(int *)(param_1 + 0xc0) - uVar4;
      iVar2 = FUN_300b09c8(*(undefined4 *)(param_1 + 0x10));
      iVar2 = iVar2 + *(int *)(param_1 + 0xc0);
      goto LAB_3012c98c;
    }
    iVar2 = *(int *)(param_1 + 0xbc) - uVar4;
    *(int *)(param_1 + 0xbc) = iVar2;
    *(int *)(param_1 + 0xc4) = iVar2;
    if ((param_2[1] & 8) != 0) {
      switch_translation_table(param_2[8],param_2[7]);
      FUN_301325e4(*(undefined4 *)(param_1 + 0xc4),uVar4);
      iVar2 = FUN_3012c748();
      if (iVar2 == 0) {
        uVar1 = 0;
        uVar3 = 0;
      }
      else {
        uVar3 = *(undefined4 *)(iVar2 + 0xdc);
        uVar1 = *(undefined4 *)(iVar2 + 0xe0);
      }
      switch_translation_table(uVar1,uVar3);
      goto LAB_3012c920;
    }
  }
  else {
    iVar2 = *(int *)(param_1 + 0xbc) - uVar4;
    *(int *)(param_1 + 0xbc) = iVar2;
LAB_3012c98c:
    *(int *)(param_1 + 0xc4) = iVar2;
  }
  FUN_301325e4(iVar2,uVar4);
LAB_3012c920:
  if ((param_2[1] & 0x300) == 0) {
    *(undefined1 *)(param_1 + 0x31) = 1;
    *(undefined2 *)(param_1 + 0x32) = 1;
  }
  else {
    *(undefined1 *)(param_1 + 0x31) = 0;
    *(undefined2 *)(param_1 + 0x32) = 0;
  }
  if ((param_2[1] & 8) == 0) {
    *(undefined4 *)(param_1 + 0xdc) = 0;
    *(undefined4 *)(param_1 + 0xe0) = 0;
  }
  else {
    *(undefined4 *)(param_1 + 0xdc) = param_2[7];
    *(undefined4 *)(param_1 + 0xe0) = param_2[8];
  }
  FUN_300b5460(param_1);
  return *(undefined4 *)(param_1 + 8);
}


