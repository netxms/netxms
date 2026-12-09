/*
** NetXMS - Network Management System
** Copyright (C) 2026 Raden Solutions
**
** This program is free software; you can redistribute it and/or modify
** it under the terms of the GNU General Public License as published by
** the Free Software Foundation; either version 2 of the License, or
** (at your option) any later version.
**
** This program is distributed in the hope that it will be useful,
** but WITHOUT ANY WARRANTY; without even the implied warranty of
** MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
** GNU General Public License for more details.
**
** You should have received a copy of the GNU General Public License
** along with this program; if not, write to the Free Software
** Foundation, Inc., 675 Mass Ave, Cambridge, MA 02139, USA.
**
** File: subnet_binding.cpp
**
** Tests for Node::checkSubnetBinding()
**
**/

#include <nms_common.h>
#include <nms_util.h>
#include <nms_core.h>
#include <testtools.h>

/**
 * Create /24 subnet with given base address and link node to it
 */
static shared_ptr<Subnet> CreateSubnet(const wchar_t *baseAddr, const shared_ptr<Node>& node)
{
   InetAddress addr = InetAddress::parse(baseAddr);
   addr.setMaskBits(24);
   shared_ptr<Subnet> subnet = make_shared<Subnet>(addr, node->getZoneUIN(), false);
   NetObjInsert(subnet, true, false);
   subnet->addNode(node);
   return subnet;
}

/**
 * Test that subnet binding check keeps correct subnet and unlinks subnet without node addresses
 */
void TestSubnetBinding()
{
   StartTest(L"Node::checkSubnetBinding() unlinks incorrect subnet");

   NewNodeData data(InetAddress::parse(L"10.254.3.1"));   // Primary address outside both subnets, so only interface addresses keep a binding
   shared_ptr<Node> node = make_shared<Node>(&data, 0);
   node->unpublish();   // Keep poll manager away from this node
   NetObjInsert(node, true, false);

   InterfaceInfo info(1);
   info.ipAddrList.add(InetAddress::parse(L"10.254.1.1"));
   AssertNotNull(node->createNewInterface(&info, false, true));

   shared_ptr<Subnet> correctSubnet = CreateSubnet(L"10.254.1.0", node);
   shared_ptr<Subnet> incorrectSubnet = CreateSubnet(L"10.254.2.0", node);
   AssertTrue(node->isDirectParent(correctSubnet->getId()));
   AssertTrue(node->isDirectParent(incorrectSubnet->getId()));

   node->checkSubnetBinding();

   AssertTrue(correctSubnet->isDirectChild(node->getId()));
   AssertTrue(node->isDirectParent(correctSubnet->getId()));
   AssertFalse(incorrectSubnet->isDirectChild(node->getId()));
   AssertFalse(node->isDirectParent(incorrectSubnet->getId()));

   incorrectSubnet->deleteObject();
   node->deleteObject();
   if (!correctSubnet->isDeleted())
      correctSubnet->deleteObject();

   EndTest();
}
