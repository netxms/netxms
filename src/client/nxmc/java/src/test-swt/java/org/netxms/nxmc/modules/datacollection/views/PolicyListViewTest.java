/**
 * NetXMS - open source network management system
 * Copyright (C) 2003-2026 Raden Solutions
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 675 Mass Ave, Cambridge, MA 02139, USA.
 */
package org.netxms.nxmc.modules.datacollection.views;

import static org.junit.jupiter.api.Assertions.assertEquals;
import static org.junit.jupiter.api.Assertions.assertNull;
import static org.junit.jupiter.api.Assumptions.assumeTrue;
import java.util.concurrent.BlockingQueue;
import java.util.concurrent.LinkedBlockingQueue;
import java.util.concurrent.TimeUnit;
import org.eclipse.swt.SWTError;
import org.eclipse.swt.SWTException;
import org.eclipse.swt.widgets.Display;
import org.junit.jupiter.api.AfterEach;
import org.junit.jupiter.api.BeforeEach;
import org.junit.jupiter.api.Test;
import org.netxms.base.NXCPCodes;
import org.netxms.base.NXCPMessage;
import org.netxms.client.NXCSession;
import org.netxms.client.objects.Template;
import org.netxms.nxmc.Registry;

/**
 * Notification of the server about end of policy editing in template policy list. Needs a display (for example Xvfb), skipped
 * without it.
 */
public class PolicyListViewTest
{
   private static final long TEMPLATE_A = 101;
   private static final long TEMPLATE_B = 102;

   private final BlockingQueue<Long> closedTemplates = new LinkedBlockingQueue<>();
   private Display display;
   private NXCSession session;
   private TestView view;

   @BeforeEach
   public void setUp()
   {
      try
      {
         display = new Display();
      }
      catch(SWTError | SWTException | UnsatisfiedLinkError | NoClassDefFoundError e)
      {
         assumeTrue(false, "Display is not available: " + e.getMessage());
      }

      session = new NXCSession("127.0.0.1") {
         @Override
         public void onPolicyEditorClose(long templateId)
         {
            closedTemplates.add(templateId);
         }
      };
      Registry.setSession(display, session);

      view = new TestView();
      view.createActions();
   }

   @AfterEach
   public void tearDown()
   {
      if (display == null)
         return;
      display.dispose();
      Registry.setSession(null, null);
   }

   @Test
   public void serverIsNotifiedAboutPreviousTemplateOnContextChange() throws Exception
   {
      view.select(createTemplate(TEMPLATE_A));
      assertNoNotification();

      view.select(createTemplate(TEMPLATE_B));
      assertEquals(TEMPLATE_A, closedTemplates.poll(10, TimeUnit.SECONDS));
      assertNoNotification();
   }

   @Test
   public void serverIsNotifiedAboutPreviousTemplateWhenContextIsCleared() throws Exception
   {
      view.select(createTemplate(TEMPLATE_A));
      view.select(null);
      assertEquals(TEMPLATE_A, closedTemplates.poll(10, TimeUnit.SECONDS));
      assertNoNotification();
   }

   /**
    * Check that there are no (more) notifications sent to the server.
    */
   private void assertNoNotification() throws InterruptedException
   {
      assertNull(closedTemplates.poll(500, TimeUnit.MILLISECONDS));
   }

   /**
    * Create template object.
    *
    * @param id object ID
    * @return template object
    */
   private Template createTemplate(long id)
   {
      NXCPMessage msg = new NXCPMessage(NXCPCodes.CMD_OBJECT);
      msg.setFieldInt32(NXCPCodes.VID_OBJECT_ID, (int)id);
      return new Template(msg, session);
   }

   /**
    * View without widgets
    */
   private static class TestView extends PolicyListView
   {
      void select(Template template)
      {
         setContext(template);
      }

      @Override
      public boolean isActive()
      {
         return false;
      }

      @Override
      public void clearMessages()
      {
      }
   }
}
