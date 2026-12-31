// SPDX-License-Identifier: BSD-2-Clause-Patent
// Exact little-endian UTRD and big-endian UPIU wire layouts. Constructors expose
// NOP, the power mode query, READ CAPACITY(16), READ(10), no-data resume and
// WRITE(10) with forced unit access; no write queries. The WRITE(10) layout follows Project-SunUEFI
// cd35a262de254850a2b23a34f56de0cdd3697795, uefi/core/storage/PianoUfsBoundedLayout.c PianoUfsBoundedBuildWrite10.
#include "UfsDmaLayout.h"
#include <Library/BaseMemoryLib.h>
#define PRDT_OFFSET 256U
#define PRDT_ENTRY_BYTES 16U
STATIC VOID Le32(UINT8 *P,UINT32 V){for(UINTN I=0;I<4;++I)P[I]=(UINT8)(V>>(8*I));}
STATIC UINT32 ReadLe32(CONST UINT8 *P){return P[0]|((UINT32)P[1]<<8)|((UINT32)P[2]<<16)|((UINT32)P[3]<<24);}
STATIC VOID Be16(UINT8 *P,UINT16 V){P[0]=(UINT8)(V>>8);P[1]=(UINT8)V;}
STATIC EFI_STATUS Init(VOID *Trd,UINTN TrdBytes,VOID *Ucd,UINTN UcdBytes,UINT64 Iova,UINTN ResponseBytes) {
  if(Trd==NULL || Ucd==NULL || TrdBytes<32 || UcdBytes<UFS_UCD_BYTES ||
     (Iova&127) || Iova>MAX_UINT64-UFS_UCD_BYTES || ResponseBytes>UFS_UCD_BYTES-UFS_RESPONSE_OFFSET)
    return EFI_INVALID_PARAMETER;
  ZeroMem(Trd,32);ZeroMem(Ucd,UFS_UCD_BYTES);UINT8 *T=Trd;
  Le32(T,(1U<<28)|(1U<<24)); // CT=UFS storage, interrupt completion, no data PRDT.
  Le32(T+8,0xF);Le32(T+16,(UINT32)Iova);Le32(T+20,(UINT32)(Iova>>32));
  Le32(T+24,(UINT32)((ResponseBytes+3)/4)|((UFS_RESPONSE_OFFSET/4)<<16));
  return EFI_SUCCESS;
}
EFI_STATUS UfsBuildNop(VOID *Trd,UINTN TrdBytes,VOID *Ucd,UINTN UcdBytes,UINT64 Iova,UINT8 Tag) {
  EFI_STATUS Status=Init(Trd,TrdBytes,Ucd,UcdBytes,Iova,32);if(EFI_ERROR(Status))return Status;
  UINT8 *Request=Ucd;Request[0]=0;Request[3]=Tag;return EFI_SUCCESS;
}
EFI_STATUS UfsCheckNop(CONST VOID *Trd,CONST VOID *Ucd,UINT8 Tag) {
  if(Trd==NULL || Ucd==NULL)return EFI_INVALID_PARAMETER;
  CONST UINT8 *T=Trd,*R=(CONST UINT8 *)Ucd+UFS_RESPONSE_OFFSET;
  if((ReadLe32(T+8)&0xFF)!=0 || (R[0]&0x3F)!=0x20 || R[3]!=Tag || R[6]!=0 || R[10]!=0 || R[11]!=0)
    return EFI_DEVICE_ERROR;
  return EFI_SUCCESS;
}
EFI_STATUS UfsBuildReadPowerMode(VOID *Trd,UINTN TrdBytes,VOID *Ucd,UINTN UcdBytes,UINT64 Iova,UINT8 Tag) {
  EFI_STATUS Status=Init(Trd,TrdBytes,Ucd,UcdBytes,Iova,32);if(EFI_ERROR(Status))return Status;
  UINT8 *R=Ucd;R[0]=0x16;R[3]=Tag;R[5]=1;R[12]=3;R[13]=2;return EFI_SUCCESS;
}
EFI_STATUS UfsBuildResumeActive(VOID *Trd,UINTN TrdBytes,VOID *Ucd,UINTN UcdBytes,UINT64 Iova,UINT8 Tag) {
  EFI_STATUS Status=Init(Trd,TrdBytes,Ucd,UcdBytes,Iova,64);if(EFI_ERROR(Status))return Status;
  UINT8 *R=Ucd;R[0]=1;R[2]=0xD0;R[3]=Tag;R[16]=0x1B;R[20]=0x10;return EFI_SUCCESS;
}
STATIC VOID Be32(UINT8 *P,UINT32 V){for(UINTN I=0;I<4;++I)P[3-I]=(UINT8)(V>>(8*I));}
STATIC UINT32 ReadBe32(CONST UINT8 *P){return ((UINT32)P[0]<<24)|((UINT32)P[1]<<16)|((UINT32)P[2]<<8)|P[3];}
EFI_STATUS UfsCheckReadResponse(CONST VOID *Trd,CONST VOID *Ucd,UINT8 Tag,UINT32 Requested,UINT32 *Transferred) {
  if(Trd==NULL || Ucd==NULL || Transferred==NULL)return EFI_INVALID_PARAMETER;
  CONST UINT8 *T=Trd,*R=(CONST UINT8 *)Ucd+UFS_RESPONSE_OFFSET;*Transferred=0;
  if((ReadLe32(T+8)&0xFF)!=0 || (R[0]&0x3F)!=0x21 || R[3]!=Tag || R[6]!=0 || R[7]!=0)return EFI_DEVICE_ERROR;
  UINT32 Residual=ReadBe32(R+12);
  // Some devices omit the underflow flag. Never accept overflow or an unbounded residual.
  if((R[1]&0x40) || Residual>Requested)return EFI_COMPROMISED_DATA;
  *Transferred=Requested-Residual;return EFI_SUCCESS;
}
BOOLEAN UfsReadSense(CONST VOID *Ucd,UINT8 *Key,UINT8 *Asc,UINT8 *Ascq) {
  if(Key)*Key=0xFF;if(Asc)*Asc=0xFF;if(Ascq)*Ascq=0xFF;
  if(Ucd==NULL || Key==NULL || Asc==NULL || Ascq==NULL)return FALSE;
  CONST UINT8 *R=(CONST UINT8 *)Ucd+UFS_RESPONSE_OFFSET;
  UINTN Length=((UINTN)R[32]<<8)|R[33],Segment=((UINTN)R[10]<<8)|R[11];
  if(Length>30 || Segment!=Length+2)return FALSE;
  UINT8 Format=R[34]&0x7F;
  if((Format==0x70 || Format==0x71) && Length>=14){*Key=R[36]&15;*Asc=R[46];*Ascq=R[47];}
  else if((Format==0x72 || Format==0x73) && Length>=8){*Key=R[35]&15;*Asc=R[36];*Ascq=R[37];}
  else return FALSE;
  return TRUE;
}
BOOLEAN UfsReadRetryable(CONST VOID *Trd,CONST VOID *Ucd,UINT8 Tag,UINT8 Lun,UINT32 Requested) {
  if(Trd==NULL || Ucd==NULL)return FALSE;
  CONST UINT8 *T=Trd,*R=(CONST UINT8 *)Ucd+UFS_RESPONSE_OFFSET;
  // Target Failure (1) can carry CHECK CONDITION sense; unknown response codes cannot.
  if((ReadLe32(T+8)&0xFF)!=0 || (R[0]&0x3F)!=0x21 || R[2]!=Lun || R[3]!=Tag || R[6]>1 || R[7]!=2)return FALSE;
  UINT32 Residual=ReadBe32(R+12);
  if((R[1]&0x40) || Residual>Requested)return FALSE;
  UINT8 Key,Asc,Ascq;if(!UfsReadSense(Ucd,&Key,&Asc,&Ascq))return FALSE;
  // UNIT ATTENTION acknowledges reset/power/parameter changes. NOT READY is
  // retryable only for the standard "logical unit is becoming ready" sense.
  return Key==6 || (Key==2 && Asc==4 && Ascq==1);
}
EFI_STATUS UfsParseCapacity(CONST VOID *Data,UINTN Bytes,UINT64 *LastLba,UINT32 *BlockBytes) {
  if(Data==NULL || LastLba==NULL || BlockBytes==NULL || Bytes<32)return EFI_INVALID_PARAMETER;
  CONST UINT8 *P=Data;*LastLba=((UINT64)ReadBe32(P)<<32)|ReadBe32(P+4);*BlockBytes=ReadBe32(P+8);
  if(*LastLba==MAX_UINT64 || *LastLba<1 || (*BlockBytes!=512 && *BlockBytes!=4096))return EFI_UNSUPPORTED;
  return EFI_SUCCESS;
}
STATIC VOID Prdt(UINT8 *T,UINT8 *R,UINT64 DataIova,UINT32 DataBytes) {
  UINT32 Entries=1+(DataBytes-1)/UFS_PRDT_MAX_DATA_BYTES;
  Le32(T+28,Entries|((PRDT_OFFSET/4)<<16));
  UINT8 *Entry=R+PRDT_OFFSET;
  for(UINT32 At=0;At<DataBytes;Entry+=PRDT_ENTRY_BYTES){
    UINT32 Bytes=MIN(DataBytes-At,UFS_PRDT_MAX_DATA_BYTES);
    UINT64 Address=DataIova+At;
    Le32(Entry,(UINT32)Address);
    Le32(Entry+4,(UINT32)(Address>>32));
    Le32(Entry+12,Bytes-1);
    At+=Bytes;
  }
}
EFI_STATUS UfsBuildReadCommand(VOID *Trd,UINTN TrdBytes,VOID *Ucd,UINTN UcdBytes,
                               UINT64 UcdIova,UINT64 DataIova,UINT32 DataBytes,
                               UINT8 Tag,UINT8 Lun,UFS_READ_COMMAND Cmd,UINT32 Lba,UINT16 Blocks) {
  if((DataIova&3) || !DataBytes || DataBytes>UFS_MAX_TRANSFER_BYTES ||
     DataIova>MAX_UINT64-DataBytes || Lun>7 || Cmd>UfsReadLba10 ||
     (Cmd==UfsReadCapacity16 && DataBytes!=32) ||
     (Cmd==UfsReadLba10 && (!Blocks || (UINT32)(Blocks-1)>MAX_UINT32-Lba ||
                             (DataBytes!=512U*Blocks && DataBytes!=4096U*Blocks))))
    return EFI_INVALID_PARAMETER;
  EFI_STATUS Status=Init(Trd,TrdBytes,Ucd,UcdBytes,UcdIova,64);if(EFI_ERROR(Status))return Status;
  UINT8 *T=Trd,*R=Ucd;Le32(T,0x15000000); // READ from device, CT=1, INT=1.
  R[0]=1;R[1]=0x40;R[2]=Lun;R[3]=Tag;Be32(R+12,DataBytes);
  UINT8 *Cdb=R+16;
  if(Cmd==UfsReadCapacity16){Cdb[0]=0x9E;Cdb[1]=0x10;Be32(Cdb+10,32);}
  else {Cdb[0]=0x28;Be32(Cdb+2,Lba);Be16(Cdb+7,Blocks);}
  Prdt(T,R,DataIova,DataBytes);
  return EFI_SUCCESS;
}
EFI_STATUS UfsBuildWrite10(VOID *Trd,UINTN TrdBytes,VOID *Ucd,UINTN UcdBytes,
                           UINT64 UcdIova,UINT64 DataIova,UINT32 DataBytes,
                           UINT8 Tag,UINT8 Lun,UINT32 Lba,UINT16 Blocks) {
  if((DataIova&3) || !DataBytes || DataBytes>UFS_MAX_TRANSFER_BYTES || DataIova>MAX_UINT64-DataBytes || Lun>7 ||
     !Blocks || (UINT32)(Blocks-1)>MAX_UINT32-Lba || (DataBytes!=512U*Blocks && DataBytes!=4096U*Blocks))
    return EFI_INVALID_PARAMETER;
  EFI_STATUS Status=Init(Trd,TrdBytes,Ucd,UcdBytes,UcdIova,64);if(EFI_ERROR(Status))return Status;
  UINT8 *T=Trd,*R=Ucd;Le32(T,0x13000000); // WRITE to device, CT=1, INT=1.
  R[0]=1;R[1]=0x20;R[2]=Lun;R[3]=Tag;Be32(R+12,DataBytes);
  UINT8 *Cdb=R+16;Cdb[0]=0x2A;Cdb[1]=0x08;Be32(Cdb+2,Lba);Be16(Cdb+7,Blocks); // FUA
  Prdt(T,R,DataIova,DataBytes);
  return EFI_SUCCESS;
}
