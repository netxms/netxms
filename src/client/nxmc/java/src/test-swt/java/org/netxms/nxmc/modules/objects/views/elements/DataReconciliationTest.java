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
package org.netxms.nxmc.modules.objects.views.elements;

import static org.junit.jupiter.api.Assertions.assertEquals;
import static org.junit.jupiter.api.Assertions.assertFalse;
import static org.junit.jupiter.api.Assertions.assertTrue;
import static org.junit.jupiter.api.Assumptions.assumeTrue;
import java.lang.reflect.Method;
import java.nio.file.Path;
import java.util.HashSet;
import java.util.Set;
import org.eclipse.swt.SWTError;
import org.eclipse.swt.SWTException;
import org.eclipse.swt.layout.GridLayout;
import org.eclipse.swt.widgets.Display;
import org.eclipse.swt.widgets.Shell;
import org.junit.jupiter.api.AfterEach;
import org.junit.jupiter.api.BeforeAll;
import org.junit.jupiter.api.BeforeEach;
import org.junit.jupiter.api.Test;
import org.junit.jupiter.api.io.TempDir;
import org.netxms.base.NXCPMessage;
import org.netxms.client.NXCSession;
import org.netxms.client.datacollection.ReconciliationStatus;
import org.netxms.client.objects.Node;
import org.netxms.nxmc.PreferenceStore;
import org.netxms.nxmc.Registry;
import org.netxms.nxmc.base.views.ViewStateListener;
import org.netxms.nxmc.modules.objects.views.ObjectOverviewView;

/**
 * Lifecycle of the refresh timer of "Data Reconciliation" overview element. Needs a display (for example Xvfb), skipped without
 * it.
 */
public class DataReconciliationTest
{
   private static final int REFRESH_INTERVAL = 10000;

   private TestDisplay display;
   private Shell shell;
   private TestView view;
   private DataReconciliation element;
   private Node node;

   @TempDir
   static Path stateDir;

   @BeforeAll
   public static void openPreferenceStore() throws Exception
   {
      Method open = PreferenceStore.class.getDeclaredMethod("open", String.class);
      open.setAccessible(true);
      open.invoke(null, stateDir.toString());
   }

   @BeforeEach
   public void setUp()
   {
      try
      {
         display = new TestDisplay();
      }
      catch(SWTError | SWTException | UnsatisfiedLinkError | NoClassDefFoundError e)
      {
         assumeTrue(false, "Display is not available: " + e.getMessage());
      }

      NXCSession session = new NXCSession("127.0.0.1") {
         @Override
         public ReconciliationStatus getReconciliationStatus(long nodeId)
         {
            return new ReconciliationStatus(new NXCPMessage(0));
         }
      };
      Registry.setSession(display, session);

      shell = new Shell(display);
      shell.setLayout(new GridLayout());
      view = new TestView();
      node = new Node(1, session);
      element = new DataReconciliation(shell, null, view);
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
   public void refreshStopsWhenCardIsRemovedRepeatedly()
   {
      for(int i = 0; i < 3; i++)
      {
         element.setObject(node);
         assertEquals(1, display.timers.size());
         assertEquals(1, view.listeners.size());

         element.dispose();
         assertTrue(element.isDisposed());
         assertTrue(display.timers.isEmpty());
         assertTrue(view.listeners.isEmpty());
      }
   }

   @Test
   public void refreshStopsWhenViewIsClosedAfterCardWasRecreated()
   {
      element.setObject(node);
      element.dispose();
      element.setObject(node);
      assertFalse(display.timers.isEmpty());

      for(ViewStateListener l : new HashSet<>(view.listeners))
         l.viewClosed(view);
      while(display.readAndDispatch())
         ;
      assertTrue(display.timers.isEmpty());
   }

   /**
    * Display that keeps track of scheduled refresh timers
    */
   private static class TestDisplay extends Display
   {
      Set<Runnable> timers = new HashSet<>();

      @Override
      protected void checkSubclass()
      {
      }

      @Override
      public void timerExec(int milliseconds, Runnable runnable)
      {
         if (milliseconds < 0)
            timers.remove(runnable);
         else if (milliseconds == REFRESH_INTERVAL)
            timers.add(runnable);
         super.timerExec(milliseconds, runnable);
      }
   }

   /**
    * View that keeps track of registered state listeners
    */
   private static class TestView extends ObjectOverviewView
   {
      Set<ViewStateListener> listeners = new HashSet<>();

      @Override
      public void requestElementLayout()
      {
      }

      @Override
      public void addStateListener(ViewStateListener listener)
      {
         super.addStateListener(listener);
         listeners.add(listener);
      }

      @Override
      public void removeStateListener(ViewStateListener listener)
      {
         super.removeStateListener(listener);
         listeners.remove(listener);
      }
   }
}
