/**
 * NetXMS - open source network management system
 * Copyright (C) 2003-2026 Victor Kirhenshtein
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
package org.netxms.nxmc.base.widgets;

import java.util.ArrayList;
import java.util.List;
import org.eclipse.jface.action.Action;
import org.eclipse.jface.action.IAction;
import org.eclipse.jface.viewers.TableViewer;
import org.eclipse.jface.viewers.ViewerRow;
import org.eclipse.swt.SWT;
import org.eclipse.swt.graphics.Point;
import org.eclipse.swt.graphics.Rectangle;
import org.eclipse.swt.widgets.Composite;
import org.eclipse.swt.widgets.Display;
import org.eclipse.swt.widgets.Listener;
import org.eclipse.swt.widgets.Menu;
import org.eclipse.swt.widgets.MenuItem;
import org.eclipse.swt.widgets.ScrollBar;
import org.eclipse.swt.widgets.Table;
import org.eclipse.swt.widgets.TableColumn;
import org.eclipse.swt.widgets.TableItem;
import org.eclipse.swt.widgets.Widget;
import org.netxms.nxmc.PreferenceStore;
import org.netxms.nxmc.Registry;
import org.netxms.nxmc.base.widgets.helpers.TableSortingListener;
import org.netxms.nxmc.localization.LocalizationHelper;
import org.netxms.nxmc.tools.RefreshTimer;
import org.netxms.nxmc.tools.WidgetHelper;
import org.xnap.commons.i18n.I18n;

/**
 * Implementation of TableViewer with column sorting support
 */
public class SortableTableViewer extends TableViewer implements SortableViewer
{
	public static final int DEFAULT_STYLE = -1;

	private boolean initialized = false;
   private List<TableColumn> columns = new ArrayList<TableColumn>(16);
	private TableSortingListener sortingListener;
	private Action actionResetColumnOrder;
	private Action actionShowAllColumns;
	private Action actionAutoSizeColumns;
	private Menu headerMenu;
	private int clickedColumnId = -1;
   private String configPrefix;
	private boolean autoResizeEnabled = true;
   private RefreshTimer packTimer;
   private int[] packBaseline = null;

   /**
    * Constructor for delayed initialization
    *
    * @param parent Parent composite for table control
    * @param style widget style
    */
   public SortableTableViewer(Composite parent, int style)
   {
      this(parent, null, null, 0, -1, style, null);
   }

	/**
    * Constructor
    *
    * @param parent Parent composite for table control
    * @param names Column names
    * @param widths Column widths (may be null)
    * @param defaultSortingColumn Index of default sorting column
    * @param defaultSortDir default sorting direction
    * @param style widget style
    */
   public SortableTableViewer(Composite parent, String[] names, int[] widths, int defaultSortingColumn, int defaultSortDir, int style)
	{
      this(parent, names, widths, defaultSortingColumn, defaultSortDir, style, null);
	}

   /**
    * Constructor with automatic persistence of column settings and toggleable auto-resize.
    * When a configuration prefix is provided, the viewer restores saved column widths, order, visibility
    * and sort state on creation, saves them on dispose, and enables column reordering.
    *
    * @param parent Parent composite for table control
    * @param names Column names
    * @param widths Default column widths (overridden by saved values if present)
    * @param defaultSortingColumn Index of default sorting column
    * @param defaultSortDir default sorting direction
    * @param style widget style
    * @param configPrefix preference store prefix for persisting column settings
    */
   public SortableTableViewer(Composite parent, String[] names, int[] widths, int defaultSortingColumn, int defaultSortDir, int style, String configPrefix)
   {
      super(new Table(parent, (style == DEFAULT_STYLE) ? (SWT.MULTI | SWT.FULL_SELECTION) : style));
      getTable().setLinesVisible(true);
      getTable().setHeaderVisible(true);
      // Packing measures every cell (native per-row measurement under GTK), so bursts of setInput/refresh
      // calls (e.g. per-DCI update notifications during template apply) must coalesce into a single pack
      packTimer = new RefreshTimer(200, getTable(), () -> packColumns(false));
      sortingListener = new TableSortingListener(this);
      if (names != null)
      {
         createColumns(names, widths, defaultSortingColumn, defaultSortDir);
         if (configPrefix != null)
            enablePersistence(configPrefix);
      }
   }

	/**
	 * Create columns
	 *
	 * @param names
	 * @param widths
	 * @param defaultSortingColumn
	 * @param defaultSortDir
	 */
	public void createColumns(String[] names, int[] widths, int defaultSortingColumn, int defaultSortDir)
	{
		if (initialized)
			return;
		initialized = true;

		for(int i = 0; i < names.length; i++)
		{
			TableColumn c = new TableColumn(getTable(), SWT.LEFT);
			columns.add(c);
			c.setText(names[i]);
			if (widths != null)
				c.setWidth(widths[i]);
         c.setData("ID", Integer.valueOf(i));
			c.addSelectionListener(sortingListener);
		}

		if ((defaultSortingColumn >= 0) && (defaultSortingColumn < names.length))
			getTable().setSortColumn(columns.get(defaultSortingColumn));
		getTable().setSortDirection(defaultSortDir);
	}

	/**
	 * Add column to viewer
	 *
	 * @param name column name
	 * @param width column width
	 * @return created column object
	 */
	public TableColumn addColumn(String name, int width)
	{
	   int index = getTable().getColumnCount();
      TableColumn c = new TableColumn(getTable(), SWT.LEFT);
      columns.add(c);
      c.setText(name);
      c.pack();
      if (width > 0)
         c.setWidth(width);
      c.setData("ID", Integer.valueOf(index));
      c.addSelectionListener(sortingListener);
      return c;
	}

	/**
	 * Get column object by id (named data with key ID)
	 * @param id Column ID
	 * @return Column object or null if object with given ID not found
	 */
	public TableColumn getColumnById(int id)
	{
	   for(TableColumn c : columns)
		{
			if (!c.isDisposed() && ((Integer)c.getData("ID") == id)) //$NON-NLS-1$
			{
				return c;
			}
		}
		return null;
	}

	/**
	 * Remove column by ID
	 *
	 * @param id column ID
	 */
	public void removeColumnById(int id)
	{
      for(TableColumn c : columns)
      {
         if (!c.isDisposed() && ((Integer)c.getData("ID") == id)) //$NON-NLS-1$
         {
            columns.remove(c);
            c.dispose();
            return;
         }
      }
	}

	/**
	 * @return the initialized
	 */
	public boolean isInitialized()
	{
		return initialized;
	}

   /**
    * Reset viewer to uninitialized state
    */
   public void reset()
   {
      initialized = false;
      columns.clear();
      packBaseline = null;
      getTable().removeAll();
      for(TableColumn c : getTable().getColumns())
         c.dispose();
   }

   /**
    * @see org.netxms.nxmc.base.widgets.SortableViewer#getColumnId(int)
    */
   @Override
   public int getColumnId(int index)
   {
      return (Integer)getTable().getColumn(index).getData("ID");
   }

   /**
    * @see org.netxms.nxmc.base.widgets.SortableViewer#getSortColumnId()
    */
   @Override
   public int getSortColumnId()
   {
      TableColumn c = getTable().getSortColumn();
      return (c != null) ? (Integer)c.getData("ID") : -1;
   }

   /**
    * @see org.netxms.nxmc.base.widgets.SortableViewer#getSortDirection()
    */
   @Override
   public int getSortDirection()
   {
      return getTable().getSortDirection();
   }

   /**
    * @see org.netxms.nxmc.base.widgets.SortableViewer#setSortColumn(int, int)
    */
   @Override
   public void setSortColumn(int columnId, int direction)
   {
      getTable().setSortColumn(getColumnById(columnId));
      getTable().setSortDirection(direction);
   }

	/**
	 * Disable sorting
	 */
	public void disableSorting()
	{
      for(TableColumn c : columns)
			c.removeSelectionListener(sortingListener);
		getTable().setSortColumn(null);
	}

   /**
    * @see org.eclipse.jface.viewers.StructuredViewer#inputChanged(java.lang.Object, java.lang.Object)
    */
   @Override
   protected void inputChanged(Object input, Object oldInput)
   {
      super.inputChanged(input, oldInput);
      if (autoResizeEnabled)
         packTimer.execute();
   }

   /**
    * @see org.eclipse.jface.viewers.AbstractTableViewer#internalRefresh(java.lang.Object, boolean)
    */
   @Override
   protected void internalRefresh(Object element, boolean updateLabels)
   {
      super.internalRefresh(element, updateLabels);
      // refresh() in viewers that call setInput() once and then drive updates via refresh()
      // would otherwise leave columns at their initial (often empty-input) packed widths
      if (autoResizeEnabled)
         packTimer.execute();
   }

	/**
	 * Pack columns unconditionally (equivalent to {@link #packColumns(boolean) packColumns(true)}).
	 */
	public void packColumns()
	{
	   packColumns(true);
	}

	/**
	 * Pack columns. When <code>force</code> is <code>false</code>, columns are packed only if automatic
	 * column resize is enabled on this viewer and content has grown past the widths of the last pack
	 * (columns are never automatically shrunk); this allows callers in refresh paths to respect the
	 * user's "Resize columns automatically" preference without paying full measurement cost on every
	 * refresh. When <code>force</code> is <code>true</code>, columns are packed unconditionally and the
	 * content baseline is reset.
	 *
	 * @param force if true, pack columns regardless of auto-resize preference and current content
	 */
	public void packColumns(boolean force)
	{
	   if (!force && !autoResizeEnabled)
	      return;

	   // Actual packing does native measurement of every cell and a full repaint, so refresh paths
	   // (which call this on every data update) only pack when some column's content is wider than
	   // it was at the last pack. Text length is used as a width proxy - plain string reads, no
	   // native calls.
	   int[] textLengths = scanColumnTextLengths();
	   if (!force && !isPackNeeded(textLengths))
	      return;
	   packBaseline = textLengths;

	   Table table = getTable();
	   // Suppress intermediate repaints so per-column resizes coalesce into a single repaint (avoids flicker on Windows)
	   table.setRedraw(false);
	   int count = table.getColumnCount();
	   // On GTK, once rows have been painted, pack() reports the previously computed column width and
	   // ignores in-place cell text changes; the pack itself triggers recomputation, so only a second
	   // pass reads widths measured from actual content. Without it columns can never shrink on GTK.
	   int passes = SWT.getPlatform().equals("gtk") ? 2 : 1;
	   for(int pass = 0; pass < passes; pass++)
	   {
	      for(int i = 0; i < count; i++)
	      {
	         TableColumn c = table.getColumn(i);
	         if (c.getResizable())
	         {
	            // setWidth(0) forces SWT to drop any cached minimum and recompute from current content,
	            // otherwise pack() on some platforms won't shrink columns that were previously wider.
	            c.setWidth(0);
	            c.pack();
	            // Add some padding for better readability
	            c.setWidth(c.getWidth() + 4);
	         }
	      }
	   }
	   table.setRedraw(true);
	   if (!Registry.IS_WEB_CLIENT)
	      getControl().redraw(); // Fixes display glitch on Windows
	}

   /**
    * Scan maximum text length for each resizable column (header text included). Non-resizable
    * columns (including hidden ones) get 0 so they never influence pack decisions.
    *
    * @return per-column maximum text length
    */
   private int[] scanColumnTextLengths()
   {
      Table table = getTable();
      int count = table.getColumnCount();
      int[] lengths = new int[count];
      boolean[] resizable = new boolean[count];
      for(int i = 0; i < count; i++)
      {
         TableColumn c = table.getColumn(i);
         resizable[i] = c.getResizable();
         if (resizable[i])
            lengths[i] = c.getText().length();
      }
      for(TableItem item : table.getItems())
      {
         for(int i = 0; i < count; i++)
         {
            if (!resizable[i])
               continue;
            int l = item.getText(i).length();
            if (l > lengths[i])
               lengths[i] = l;
         }
      }
      return lengths;
   }

   /**
    * Check if automatic pack is needed given current per-column text lengths. Pack is needed if
    * there is no baseline, column count changed, or some column's content grew past the baseline.
    *
    * @param textLengths current per-column maximum text lengths
    * @return true if columns should be packed
    */
   private boolean isPackNeeded(int[] textLengths)
   {
      if ((packBaseline == null) || (packBaseline.length != textLengths.length))
         return true;
      for(int i = 0; i < textLengths.length; i++)
         if (textLengths[i] > packBaseline[i])
            return true;
      return false;
   }

   /**
    * Reset content baseline used by automatic column resize, so that the next automatic pack will
    * resize columns unconditionally (allowing them to shrink). Intended for views to call when the
    * viewer's context changes (e.g. a different object is selected) and column widths from the
    * previous content should not be retained.
    */
   public void resetAutoResizeBaseline()
   {
      packBaseline = null;
   }

   /**
    * Get column index at given point
    *
    * @param p
    * @return
    */
   public TableColumn getColumnAtPoint(Point p)
   {
      TableItem item = getTable().getItem(p);
      if (item == null)
         return null;
      int columnCount = getTable().getColumnCount();
      for(int i = 0; i < columnCount; i++)
      {
         Rectangle rect = item.getBounds(i);
         if (rect.contains(p))
         {
            return getTable().getColumn(i);
         }
      }
      return null;
   }

   /**
    * Enable column reordering with persistence.
    */
   public void enableColumnReordering()
   {
      enableColumnReordering(true);
   }

   /**
    * Enable column reordering.
    *
    * @param persist if true, column order is saved/restored between restarts
    */
   public void enableColumnReordering(boolean persist)
   {
      final I18n i18n = LocalizationHelper.getI18n(SortableTableViewer.class);
      Table table = getTable();
      for(TableColumn c : table.getColumns())
         c.setMoveable(true);
      table.setData("persistColumnOrder", Boolean.valueOf(persist));

      // Called again after reset() recreates columns - header menu and its listeners already exist
      if (headerMenu != null)
         return;

      actionResetColumnOrder = new Action(i18n.tr("Restore default column order")) {
         @Override
         public void run()
         {
            resetColumnOrder();
         }
      };

      actionShowAllColumns = new Action(i18n.tr("Show all columns")) {
         @Override
         public void run()
         {
            showAllColumns();
         }
      };

      // Pop-up menu parent is the shell, so it must be disposed explicitly together with the table
      headerMenu = new Menu(table);
      table.addDisposeListener(e -> headerMenu.dispose());
      headerMenu.addListener(SWT.Show, e -> {
         for(MenuItem item : headerMenu.getItems())
            item.dispose();

         int visibleCount = 0;
         for(TableColumn c : table.getColumns())
            if (c.getData("savedWidth") == null)
               visibleCount++;

         if (clickedColumnId >= 0)
         {
            TableColumn clickedColumn = getColumnById(clickedColumnId);
            if (clickedColumn != null && clickedColumn.getData("savedWidth") == null)
            {
               MenuItem hideItem = new MenuItem(headerMenu, SWT.PUSH);
               hideItem.setText(i18n.tr("Hide \"{0}\"", clickedColumn.getText()));
               hideItem.addListener(SWT.Selection, ev -> hideColumn(clickedColumnId));
               hideItem.setEnabled(visibleCount > 1);
            }
         }

         if (hasHiddenColumns())
         {
            MenuItem showAllItem = new MenuItem(headerMenu, SWT.PUSH);
            showAllItem.setText(i18n.tr("Show all columns"));
            showAllItem.addListener(SWT.Selection, ev -> showAllColumns());

            MenuItem showCascade = new MenuItem(headerMenu, SWT.CASCADE);
            showCascade.setText(i18n.tr("Show column"));
            Menu showMenu = new Menu(headerMenu);
            showCascade.setMenu(showMenu);

            int[] order = table.getColumnOrder();
            for(int idx : order)
            {
               TableColumn c = table.getColumn(idx);
               if (c.getData("savedWidth") != null)
               {
                  int colId = (Integer)c.getData("ID");
                  MenuItem showItem = new MenuItem(showMenu, SWT.PUSH);
                  showItem.setText(c.getText());
                  showItem.addListener(SWT.Selection, ev -> showColumn(colId));
               }
            }
         }

         new MenuItem(headerMenu, SWT.SEPARATOR);
         MenuItem fitItem = new MenuItem(headerMenu, SWT.PUSH);
         fitItem.setText(i18n.tr("Fit columns to content"));
         fitItem.addListener(SWT.Selection, ev -> packColumns(true));
         MenuItem resetItem = new MenuItem(headerMenu, SWT.PUSH);
         resetItem.setText(i18n.tr("Restore default column order"));
         resetItem.addListener(SWT.Selection, ev -> resetColumnOrder());
      });

      table.addListener(SWT.MenuDetect, event -> {
         Point pt = table.getDisplay().map(null, table, new Point(event.x, event.y));
         if (table.getItem(pt) == null && pt.y < table.getHeaderHeight())
         {
            event.doit = false;
            // In web client control's context menu is opened by the browser and replaced with header menu by Show event filter
            Menu contextMenu = table.getMenu();
            if (Registry.IS_WEB_CLIENT && (contextMenu != null) && contextMenu.isListening(SWT.Show))
               return;
            clickedColumnId = getColumnIdAtHeaderPoint(pt);
            headerMenu.setLocation(event.x, event.y);
            headerMenu.setVisible(true);
         }
      });

      // RAP client opens control's context menu by itself on right click, before server receives MenuDetect event,
      // so setting doit to false cannot suppress it. Instead, Show event for that menu is intercepted when cursor is
      // over the header: menu is left without items, which makes RAP client close it, and header menu is shown.
      if (Registry.IS_WEB_CLIENT)
      {
         final Display display = table.getDisplay();
         final Listener contextMenuFilter = event -> {
            Menu contextMenu = table.getMenu();
            if ((contextMenu == null) || (event.widget != contextMenu))
               return;
            Point cursor = display.getCursorLocation();
            Point pt = display.map(null, table, cursor);
            if ((pt.x < 0) || (pt.x >= table.getSize().x) || (pt.y < 0) || (pt.y >= table.getHeaderHeight()) || (table.getItem(pt) != null))
               return;
            event.type = SWT.None; // Stop delivery to menu's own listeners so it is not filled
            for(MenuItem item : contextMenu.getItems())
               item.dispose();
            clickedColumnId = getColumnIdAtHeaderPoint(pt);
            headerMenu.setLocation(cursor);
            headerMenu.setVisible(true);
         };
         display.addFilter(SWT.Show, contextMenuFilter);
         table.addDisposeListener(e -> display.removeFilter(SWT.Show, contextMenuFilter));
      }
   }

   /**
    * Reset column order to default sequential order.
    */
   public void resetColumnOrder()
   {
      Table table = getTable();
      int count = table.getColumnCount();
      int[] order = new int[count];
      for(int i = 0; i < count; i++)
         order[i] = i;
      table.setColumnOrder(order);
   }

   /**
    * Hide column by ID (save width, set width to 0, make non-resizable).
    *
    * @param columnId column ID
    */
   public void hideColumn(int columnId)
   {
      TableColumn column = getColumnById(columnId);
      if (column == null || column.getData("savedWidth") != null)
         return;
      column.setData("savedWidth", Integer.valueOf(column.getWidth()));
      column.setWidth(0);
      column.setResizable(false);
   }

   /**
    * Show column by ID (restore width, make resizable, clear saved width).
    *
    * @param columnId column ID
    */
   public void showColumn(int columnId)
   {
      TableColumn column = getColumnById(columnId);
      if (column == null || column.getData("savedWidth") == null)
         return;
      int width = (Integer)column.getData("savedWidth");
      column.setData("savedWidth", null);
      column.setResizable(true);
      if (width > 0)
         column.setWidth(width);
      else
         column.pack();
   }

   /**
    * Show all hidden columns.
    */
   public void showAllColumns()
   {
      for(TableColumn c : getTable().getColumns())
      {
         if (c.getData("savedWidth") != null)
         {
            int id = (Integer)c.getData("ID");
            showColumn(id);
         }
      }
   }

   /**
    * Check if any columns are hidden.
    *
    * @return true if there are hidden columns
    */
   public boolean hasHiddenColumns()
   {
      for(TableColumn c : getTable().getColumns())
         if (c.getData("savedWidth") != null)
            return true;
      return false;
   }

   /**
    * Get column ID at the given header point by walking columns in display order.
    *
    * @param pt point relative to the table
    * @return column ID or -1 if not found
    */
   private int getColumnIdAtHeaderPoint(Point pt)
   {
      Table table = getTable();
      int[] order = table.getColumnOrder();
      int scrollOffset = 0;
      ScrollBar hBar = table.getHorizontalBar();
      if (hBar != null)
         scrollOffset = hBar.getSelection();
      int x = scrollOffset;
      for(int idx : order)
      {
         TableColumn c = table.getColumn(idx);
         int w = c.getWidth();
         if (pt.x >= x - scrollOffset && pt.x < x - scrollOffset + w)
         {
            Object id = c.getData("ID");
            return (id instanceof Integer) ? (Integer)id : -1;
         }
         x += w;
      }
      return -1;
   }

   /**
    * Get action for resetting column order to default. Returns null if column reordering is not enabled.
    *
    * @return action for resetting column order or null
    */
   public Action getResetColumnOrderAction()
   {
      return actionResetColumnOrder;
   }

   /**
    * Get action for showing all hidden columns. Returns null if column reordering is not enabled.
    *
    * @return action for showing all hidden columns or null
    */
   public Action getShowAllColumnsAction()
   {
      return actionShowAllColumns;
   }

   /**
    * Enable persistence of column settings (widths, order, visibility, sort state) and automatic
    * column resize preference for this viewer. Restores saved values on creation, installs dispose
    * listener that saves them, and enables column reordering.
    *
    * @param configPrefix preference store prefix for persisting column settings
    */
   public void enablePersistence(String configPrefix)
   {
      this.configPrefix = configPrefix;
      if (actionResetColumnOrder == null)
         enableColumnReordering();
      WidgetHelper.restoreTableViewerSettings(this, configPrefix);
      autoResizeEnabled = PreferenceStore.getInstance().getAsBoolean(configPrefix + ".autoResizeColumns", true);
      getTable().addDisposeListener(e -> {
         WidgetHelper.saveTableViewerSettings(this, configPrefix);
         PreferenceStore.getInstance().set(configPrefix + ".autoResizeColumns", autoResizeEnabled);
      });
   }

   /**
    * Check if automatic column resize is currently enabled on this viewer.
    *
    * @return true if automatic column resize is enabled
    */
   public boolean isAutoResizeEnabled()
   {
      return autoResizeEnabled;
   }

   /**
    * Set automatic column resize state. Updates toggle action if it has been created. When enabling,
    * columns are packed immediately.
    *
    * @param enabled new state
    */
   public void setAutoResizeEnabled(boolean enabled)
   {
      autoResizeEnabled = enabled;
      if (actionAutoSizeColumns != null)
         actionAutoSizeColumns.setChecked(enabled);
      if (enabled)
         packColumns(true);
   }

   /**
    * Get action for toggling automatic column resize. Returns null if this viewer was not constructed
    * with a configuration prefix (auto-resize state is then fixed and no persistence is available).
    *
    * @return check-box action for toggling automatic column resize, or null
    */
   public Action getAutoSizeColumnsAction()
   {
      if (configPrefix == null)
         return null;
      if (actionAutoSizeColumns == null)
      {
         final I18n i18n = LocalizationHelper.getI18n(SortableTableViewer.class);
         actionAutoSizeColumns = new Action(i18n.tr("Resize columns automatically"), IAction.AS_CHECK_BOX) {
            @Override
            public void run()
            {
               autoResizeEnabled = isChecked();
               if (autoResizeEnabled)
                  packColumns(true);
            }
         };
         actionAutoSizeColumns.setChecked(autoResizeEnabled);
      }
      return actionAutoSizeColumns;
   }

   /**
    * @see org.eclipse.jface.viewers.TableViewer#getViewerRowFromItem(org.eclipse.swt.widgets.Widget)
    */
	@Override
	public ViewerRow getViewerRowFromItem(Widget item)
	{
		return super.getViewerRowFromItem(item);
	}
}
