/*
** NetXMS - Network Management System
** Driver for HPE iLO controllers
** Copyright (C) 2003-2024 Victor Kirhenshtein
**
** This program is free software; you can redistribute it and/or modify
** it under the terms of the GNU Lesser General Public License as published by
** the Free Software Foundation; either version 3 of the License, or
** (at your option) any later version.
**
** This program is distributed in the hope that it will be useful,
** but WITHOUT ANY WARRANTY; without even the implied warranty of
** MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
** GNU General Public License for more details.
**
** You should have received a copy of the GNU Lesser General Public License
** along with this program; if not, write to the Free Software
** Foundation, Inc., 675 Mass Ave, Cambridge, MA 02139, USA.
**
** File: ilo.cpp
**/

#include "hpe.h"

/**
 * Get driver name
 */
const TCHAR *ILODriver::getName()
{
   return _T("HPE-ILO");
}

/**
 * Get driver version
 */
const TCHAR *ILODriver::getVersion()
{
   return NETXMS_VERSION_STRING;
}

/**
 * Check if given device can be potentially supported by driver
 *
 * @param oid Device OID
 */
int ILODriver::isPotentialDevice(const SNMP_ObjectId& oid)
{
   return oid.startsWith({ 1, 3, 6, 1, 4, 1, 232, 9, 4 }) ? 255 : 0;
}

/**
 * Check if given device is supported by driver
 *
 * @param context device context
 * @param oid Device OID
 */
bool ILODriver::isDeviceSupported(DeviceContext *context, const SNMP_ObjectId& oid)
{
   return true;
}

/**
 * Highest iLO generation that has firmware platform in the registry (platforms "ilo4" ... "ilo8")
 */
#define MAX_ILO_GENERATION 8

/**
 * Read iLO system description: "Integrated Lights-Out <generation> <firmware version> <firmware date>". Generation
 * is 0 and version is empty if the description does not have this form. Version can be nullptr if not needed.
 */
static void ParseSystemDescription(const SNMP_Variable *sysDescr, int *generation, wchar_t *version, size_t size)
{
   *generation = 0;
   if (version != nullptr)
      *version = 0;
   if ((sysDescr == nullptr) || (sysDescr->getType() != ASN_OCTET_STRING))
      return;

   wchar_t text[256];
   sysDescr->getValueAsString(text, 256);
   static const wchar_t prefix[] = L"Integrated Lights-Out ";
   if (wcsncmp(text, prefix, wcslen(prefix)) != 0)
      return;

   wchar_t *p = &text[wcslen(prefix)];
   wchar_t *eptr;
   long n = wcstol(p, &eptr, 10);
   if ((eptr == p) || (*eptr != L' ') || (n < 4) || (n > MAX_ILO_GENERATION))
      return;
   *generation = static_cast<int>(n);
   if (version == nullptr)
      return;

   p = eptr;
   while(*p == L' ')
      p++;
   wchar_t *end = wcschr(p, L' ');
   if (end != nullptr)
      *end = 0;
   wcslcpy(version, p, size);
}

/**
 * Get iLO generation from system object ID: last element 10 ... 14 is iLO 4 ... 8. For object ID this driver does
 * not know, generation from system description is used. Returns 0 if generation is not known.
 */
static int GetGeneration(const SNMP_Variable *sysObjectId, int descriptionGeneration)
{
   if ((sysObjectId == nullptr) || (sysObjectId->getType() != ASN_OBJECT_ID))
      return descriptionGeneration;
   SNMP_ObjectId oid = sysObjectId->getValueAsObjectId();
   // TODO: object ID .14 for iLO 8 follows the pattern of earlier generations; check it against a real device or a new MIB version
   if (!oid.startsWith({ 1, 3, 6, 1, 4, 1, 232, 9, 4 }) || (oid.length() != 10) || (oid.getLastElement() < 10) || (oid.getLastElement() > 14))
      return descriptionGeneration;
   return static_cast<int>(oid.getLastElement()) - 6;
}

/**
 * Get hardware information from device. Product name is taken from controller model, or from system object ID
 * and system description for a model this driver does not know.
 *
 * @param context device context
 * @param node Node
 * @param driverData driver data
 * @param hwInfo pointer to hardware information structure to fill
 * @return true if hardware information is available
 */
bool ILODriver::getHardwareInformation(DeviceContext *context, NObject *node, DriverData *driverData, DeviceHardwareInfo *hwInfo)
{
   SNMP_Transport *snmp = context->getSNMPTransport();
   _tcscpy(hwInfo->vendor, _T("Hewlett Packard Enterprise"));

   SNMP_PDU request(SNMP_GET_REQUEST, SnmpNewRequestId(), snmp->getSnmpVersion());
   request.bindVariable(new SNMP_Variable({ 1, 3, 6, 1, 4, 1, 232, 9, 2, 2, 21, 0 })); // cpqSm2CntlrModel
   request.bindVariable(new SNMP_Variable({ 1, 3, 6, 1, 2, 1, 1, 2, 0 }));  // sysObjectID
   request.bindVariable(new SNMP_Variable({ 1, 3, 6, 1, 2, 1, 1, 1, 0 }));  // sysDescr

   SNMP_PDU *response;
   if (snmp->doRequest(&request, &response) == SNMP_ERR_SUCCESS)
   {
      const SNMP_Variable *v = response->getVariable(0);
      if (v != nullptr)
      {
         switch(v->getValueAsInt())
         {
            case 2:
               _tcscpy(hwInfo->productName, _T("EISA Remote Insight"));
               break;
            case 3:
               _tcscpy(hwInfo->productName, _T("PCI Remote Insight"));
               break;
            case 4:
               _tcscpy(hwInfo->productName, _T("Remote Insight Lights-Out"));
               break;
            case 5:
               _tcscpy(hwInfo->productName, _T("Integrated Remote Insight Lights-Out"));
               break;
            case 6:
               _tcscpy(hwInfo->productName, _T("Remote Insight Lights-Out Version II"));
               break;
            case 7:
               _tcscpy(hwInfo->productName, _T("Integrated Lights-Out 2"));
               break;
            case 8:
               _tcscpy(hwInfo->productName, _T("Integrated Lights-Out 100"));
               break;
            case 9:
               _tcscpy(hwInfo->productName, _T("Integrated Lights-Out 3"));
               break;
            case 10:
               _tcscpy(hwInfo->productName, _T("Integrated Lights-Out 4"));
               break;
            case 11:
               _tcscpy(hwInfo->productName, _T("Integrated Lights-Out 5"));
               break;
            case 12:
               _tcscpy(hwInfo->productName, _T("Integrated Lights-Out 6"));
               break;
            case 13:
               _tcscpy(hwInfo->productName, _T("Integrated Lights-Out 7"));
               break;
         }
      }

      int descriptionGeneration;
      ParseSystemDescription(response->getVariable(2), &descriptionGeneration, nullptr, 0);
      int generation = GetGeneration(response->getVariable(1), descriptionGeneration);
      if ((hwInfo->productName[0] == 0) && (generation != 0))
         nx_swprintf(hwInfo->productName, 128, L"Integrated Lights-Out %d", generation);

      delete response;
   }
   return true;
}

/**
 * Get firmware information from device: iLO firmware as main firmware. Platform depends on iLO generation,
 * which is known from system object ID or system description. Firmware revision object can be shorter than the
 * version (MIB limits it to 5 characters, while iLO 7 has versions like 1.25.01), so version from system
 * description is used when it extends the firmware revision, or when firmware revision is not available.
 * System ROM (UEFI / BIOS of the host server) is added as other firmware without platform: on the iLO node it is
 * not part of the object's own boot chain, and its version scheme (ROM family and version or date) is not defined.
 * It is read with a separate request, so an iLO that does not implement the standard equipment MIB still reports
 * its own firmware over SNMPv1.
 *
 * @param context device context
 * @param node Node
 * @param driverData driver data
 * @param firmware list of firmware to fill
 * @return true if firmware information was read from device
 */
bool ILODriver::getFirmwareInformation(DeviceContext *context, NObject *node, DriverData *driverData, StructArray<FirmwareInfo> *firmware)
{
   SNMP_Transport *snmp = context->getSNMPTransport();

   SNMP_PDU request(SNMP_GET_REQUEST, SnmpNewRequestId(), snmp->getSnmpVersion());
   request.bindVariable(new SNMP_Variable({ 1, 3, 6, 1, 2, 1, 1, 2, 0 }));  // sysObjectID
   request.bindVariable(new SNMP_Variable({ 1, 3, 6, 1, 4, 1, 232, 9, 2, 2, 2, 0 }));  // cpqSm2CntlrRomRevision
   request.bindVariable(new SNMP_Variable({ 1, 3, 6, 1, 2, 1, 1, 1, 0 }));  // sysDescr

   SNMP_PDU *response;
   if (snmp->doRequest(&request, &response) != SNMP_ERR_SUCCESS)
      return false;

   int descriptionGeneration;
   wchar_t descriptionVersion[64];
   ParseSystemDescription(response->getVariable(2), &descriptionGeneration, descriptionVersion, 64);
   int generation = GetGeneration(response->getVariable(0), descriptionGeneration);

   wchar_t raw[256] = L"";
   const SNMP_Variable *v = response->getVariable(1);
   if ((v != nullptr) && (v->getType() == ASN_OCTET_STRING))
   {
      v->getValueAsString(raw, 256);
      TrimW(raw);
   }
   size_t rawLength = wcslen(raw);
   if ((descriptionVersion[0] != 0) && ((rawLength == 0) || (!wcsncmp(descriptionVersion, raw, rawLength) && (descriptionVersion[rawLength] == L'.'))))
      wcslcpy(raw, descriptionVersion, 256);

   if (raw[0] != 0)
   {
      wchar_t name[64] = L"iLO", platform[64] = L"", version[64] = L"";
      if (generation != 0)
      {
         nx_swprintf(name, 64, L"iLO %d", generation);
         nx_swprintf(platform, 64, L"ilo%d", generation);
         NormalizeIntDotFirmwareVersion(raw, version, 64);
      }
      AddFirmwareInfo(firmware, FirmwareRole::MAIN, name, platform, version, raw);
   }

   delete response;

   bool success = (firmware->size() > 0) || NetworkDeviceDriver::getFirmwareInformation(context, node, driverData, firmware);

   wchar_t systemRom[256];
   if (SnmpGetEx(snmp, { 1, 3, 6, 1, 4, 1, 232, 1, 2, 6, 1, 0 }, systemRom, sizeof(systemRom), SG_STRING_RESULT) == SNMP_ERR_SUCCESS)  // cpqSeSysRomVer
   {
      TrimW(systemRom);
      if (systemRom[0] != 0)
      {
         AddFirmwareInfo(firmware, FirmwareRole::OTHER, L"System ROM", L"", L"", systemRom);
         success = true;
      }
   }
   return success;
}

/**
 * Handler for interface walk
 */
static uint32_t HandlerInterfaceList(SNMP_Variable *var, SNMP_Transport *snmp, InterfaceList *ifList)
{
   SNMP_ObjectId oid = var->getName();

   SNMP_PDU request(SNMP_GET_REQUEST, SnmpNewRequestId(), snmp->getSnmpVersion());
   oid.changeElement(12, 4); // cpqSm2NicMacAddress
   request.bindVariable(new SNMP_Variable(oid));
   oid.changeElement(12, 5); // cpqSm2NicIpAddress
   request.bindVariable(new SNMP_Variable(oid));
   oid.changeElement(12, 6); // cpqSm2NicIpSubnetMask
   request.bindVariable(new SNMP_Variable(oid));
   oid.changeElement(12, 12); // cpqSm2NicMtu
   request.bindVariable(new SNMP_Variable(oid));
   oid.changeElement(12, 9); // cpqSm2NicSpeed
   request.bindVariable(new SNMP_Variable(oid));
   oid.changeElement(12, 3); // cpqSm2NicType
   request.bindVariable(new SNMP_Variable(oid));

   SNMP_PDU *response;
   if (snmp->doRequest(&request, &response) == SNMP_ERR_SUCCESS)
   {
      if (response->getNumVariables() == request.getNumVariables())
      {
         InterfaceInfo *iface = new InterfaceInfo(oid.getLastElement());
         var->getValueAsString(iface->name, MAX_DB_STRING);
         if (iface->name[0] == 0)
         {
            _sntprintf(iface->name, MAX_DB_STRING, _T("eth%u"), oid.getLastElement());
         }

         response->getVariable(0)->getRawValue(iface->macAddr, sizeof(iface->macAddr));

         InetAddress addr(ntohl(response->getVariable(1)->getValueAsUInt()));
         InetAddress mask(ntohl(response->getVariable(2)->getValueAsUInt()));
         if (addr.isValid() && mask.isValid())
         {
            addr.setMaskBits(BitsInMask(mask.getAddressV4()));
            iface->ipAddrList.add(addr);
         }

         iface->mtu = response->getVariable(3)->getValueAsUInt();
         iface->speed = static_cast<uint64_t>(response->getVariable(4)->getValueAsUInt()) * _ULL(1000000);  // Mbps to bps

         int type = response->getVariable(5)->getValueAsInt();
         if (type == 2)
            iface->type = IFTYPE_ETHERNET_CSMACD;
         else if (type == 3)
            iface->type = IFTYPE_ISO88025_TOKENRING;

         ifList->add(iface);
      }
      delete response;
   }

   return SNMP_ERR_SUCCESS;
}

/**
 * Get list of interfaces for given node
 *
 * @param context device context
 * @param node Node
 */
InterfaceList *ILODriver::getInterfaces(DeviceContext *context, NObject *node, DriverData *driverData, bool useIfXTable)
{
   SNMP_Transport *snmp = context->getSNMPTransport();
   InterfaceList *ifList = new InterfaceList(8);
   if (SnmpWalk(snmp, _T(".1.3.6.1.4.1.232.9.2.5.1.1.2"), HandlerInterfaceList, ifList) != SNMP_ERR_SUCCESS)
      delete_and_null(ifList);
   return ifList;
}

/**
 * Base OID for iLO NICs
 */
static SNMP_ObjectId s_cpqSm2NicEnabledStatus(SNMP_ObjectId::parse(_T(".1.3.6.1.4.1.232.9.2.5.1.1.7")));

/**
 * Get interface state. Both states must be set to UNKNOWN if cannot be read from device.
 *
 * @param context device context
 * @param node Node
 * @param driverData driver's data
 * @param ifIndex interface index
 * @param ifName interface name
 * @param ifType interface type
 * @param ifTableSuffixLen length of interface table suffix
 * @param ifTableSuffix interface table suffix
 * @param adminState OUT: interface administrative state
 * @param operState OUT: interface operational state
 * @param speed OUT: updated interface speed
 */
void ILODriver::getInterfaceState(DeviceContext *context, NObject *node, DriverData *driverData, uint32_t ifIndex, const TCHAR *ifName,
         uint32_t ifType, int ifTableSuffixLen, const uint32_t *ifTableSuffix, InterfaceAdminState *adminState, InterfaceOperState *operState, uint64_t *speed)
{
   SNMP_Transport *snmp = context->getSNMPTransport();
   SNMP_ObjectId oid(s_cpqSm2NicEnabledStatus, ifIndex);

   SNMP_PDU request(SNMP_GET_REQUEST, SnmpNewRequestId(), snmp->getSnmpVersion());
   request.bindVariable(new SNMP_Variable(oid));
   oid.changeElement(12, 11); // cpqSm2NicCondition
   request.bindVariable(new SNMP_Variable(oid));
   oid.changeElement(12, 9); // cpqSm2NicSpeed
   request.bindVariable(new SNMP_Variable(oid));

   SNMP_PDU *response;
   if (snmp->doRequest(&request, &response) == SNMP_ERR_SUCCESS)
   {
      if (response->getNumVariables() == request.getNumVariables())
      {
         switch(response->getVariable(0)->getValueAsInt())
         {
            case 2:
               *adminState = IF_ADMIN_STATE_UP;
               break;
            case 3:
               *adminState = IF_ADMIN_STATE_DOWN;
               break;
            default:
               *adminState = IF_ADMIN_STATE_UNKNOWN;
               break;
         }

         switch(response->getVariable(1)->getValueAsInt())
         {
            case 2:
            case 3:  // degraded - consider it still up
               *operState = IF_OPER_STATE_UP;
               break;
            case 4:
               *operState = IF_OPER_STATE_DOWN;
               break;
            default:
               *operState = IF_OPER_STATE_UNKNOWN;
               break;
         }

         *speed = static_cast<uint64_t>(response->getVariable(2)->getValueAsUInt()) * _ULL(1000000);  // Mbps to bps
      }
      else
      {
         *adminState = IF_ADMIN_STATE_UNKNOWN;
         *operState = IF_OPER_STATE_UNKNOWN;
      }
      delete response;
   }
   else
   {
      *adminState = IF_ADMIN_STATE_UNKNOWN;
      *operState = IF_OPER_STATE_UNKNOWN;
   }
}
