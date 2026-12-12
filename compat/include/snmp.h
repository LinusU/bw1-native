/* SNMP extension API (snmp.h): object identifiers, variable bindings and the extension entry
 * points. Layouts follow the SNMP extension agent interface. */
#ifndef BW1_COMPAT_SNMP_H
#define BW1_COMPAT_SNMP_H

#include "windows.h"

#define SNMPAPI BOOL
#define SNMP_FUNC_TYPE
#define SNMPAPI_NOERROR 1
#define SNMPAPI_ERROR 0
#define SNMP_MEM_ALLOC_ERROR 1

#define ASN_UNIVERSAL 0x00
#define ASN_INTEGER 0x02
#define ASN_OCTETSTRING 0x04
#define ASN_NULL 0x05
#define ASN_OBJECTIDENTIFIER 0x06
#define ASN_SEQUENCE 0x30
#define ASN_IPADDRESS 0x40
#define ASN_COUNTER 0x41
#define ASN_GAUGE 0x42
#define ASN_TIMETICKS 0x43
#define ASN_OPAQUE 0x44

#define SNMP_PDU_GET 0xa0
#define SNMP_PDU_GETNEXT 0xa1
#define SNMP_PDU_SET 0xa3

typedef long AsnInteger32; /* the decomp passes long* for these */
typedef unsigned long AsnCounter32;
typedef unsigned long AsnGauge32;
typedef unsigned long AsnTimeticks;

typedef struct AsnObjectIdentifier
{
	UINT  idLength;
	UINT* ids;
} AsnObjectIdentifier;

typedef struct AsnOctetString
{
	BYTE* stream;
	UINT  length;
	BOOL  dynamic;
} AsnOctetString;

typedef AsnOctetString AsnAddress;

typedef union AsnValue
{
	AsnInteger32       number;
	AsnOctetString     string;
	AsnObjectIdentifier object;
	AsnOctetString     address;
	AsnCounter32       counter;
	AsnGauge32         gauge;
	AsnTimeticks       ticks;
	AsnOctetString     arbitrary;
} AsnValue;

typedef struct AsnObjectValue
{
	UINT     asnType;
	AsnValue asnValue;
} AsnObjectValue;

typedef struct SnmpVarBind
{
	AsnObjectIdentifier name;
	AsnObjectValue      value;
} SnmpVarBind;

typedef struct SnmpVarBindList
{
	SnmpVarBind* list;
	UINT         len;
} SnmpVarBindList;

typedef BOOL(SNMP_FUNC_TYPE* PFNSNMPEXTENSIONINIT)(DWORD up_time, HANDLE* trap_event,
                                                   AsnObjectIdentifier* first_supported_region);
typedef BOOL(SNMP_FUNC_TYPE* PFNSNMPEXTENSIONINITEX)(AsnObjectIdentifier* next_supported_region);
typedef BOOL(SNMP_FUNC_TYPE* PFNSNMPEXTENSIONQUERY)(BYTE pdu_type, SnmpVarBindList* var_bind_list,
                                                    AsnInteger32* error_status, AsnInteger32* error_index);
typedef BOOL(SNMP_FUNC_TYPE* PFNSNMPEXTENSIONTRAP)(AsnObjectIdentifier* enterprise_oid,
                                                   AsnInteger32* generic_trap_id, AsnInteger32* specific_trap_id,
                                                   AsnTimeticks* time_stamp, SnmpVarBindList* var_bind_list);

#ifdef __cplusplus
extern "C" {
#endif

BOOL SNMP_FUNC_TYPE SnmpExtensionInit(DWORD up_time, HANDLE* trap_event, AsnObjectIdentifier* first_supported_region);
BOOL SNMP_FUNC_TYPE SnmpExtensionInitEx(AsnObjectIdentifier* next_supported_region);
BOOL SNMP_FUNC_TYPE SnmpExtensionQuery(BYTE pdu_type, SnmpVarBindList* var_bind_list, AsnInteger32* error_status,
                                       AsnInteger32* error_index);
BOOL SNMP_FUNC_TYPE SnmpExtensionTrap(AsnObjectIdentifier* enterprise_oid, AsnInteger32* generic_trap_id,
                                      AsnInteger32* specific_trap_id, AsnTimeticks* time_stamp,
                                      SnmpVarBindList* var_bind_list);

VOID SNMP_FUNC_TYPE SnmpUtilOidFree(AsnObjectIdentifier* oid);
BOOL SNMP_FUNC_TYPE SnmpUtilOidCpy(AsnObjectIdentifier* dst, AsnObjectIdentifier* src);
INT SNMP_FUNC_TYPE SnmpUtilOidNCmp(AsnObjectIdentifier* oid1, AsnObjectIdentifier* oid2, UINT sub_ids);
VOID SNMP_FUNC_TYPE SnmpUtilVarBindFree(SnmpVarBind* var_bind);

#ifdef __cplusplus
}
#endif

#endif /* BW1_COMPAT_SNMP_H */
