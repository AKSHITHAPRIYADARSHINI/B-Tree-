*** B Tree Index *** 
------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------
How to Run 
Enter "make test_assign4_1"
Enter "make execute_test1" to run the first test case (test_assign_4_1.c)
Enter "make test_expr"
Enter "make execute_test2" to run the second test case (test_expr)
# B-Tree Implementation

This B-Tree system provides efficient operations for managing an index with support for search, insertion, deletion, node management, administrative tasks, and more. The functions are modularly organized into distinct categories, ensuring ease of maintenance, scalability, and performance.

## Functions Breakdown

### Search Operations
* **searchKeyInTree**: Scans the B-tree nodes for a specific key.
* **findKey**: Locates a given key and returns its associated record ID.

### Insertion Operations
* **insertAtIndex**: Inserts a value at a designated position within a node.
* **insertTreeIndex**: Adds a value to the tree’s indexing structure.
* **insertKey**: Inserts a new key and its record ID pair into the B-tree.

### Deletion Operations
* **deleteAtIndex**: Removes a value from a specified index within a node.
* **deleteKey**: Deletes a key from the B-tree while maintaining balance.

### Node Management
* **obtainright_child** / **obtainleft_child**: Retrieve the right/left child nodes.
* **updateNodes**: Refreshes node information after structural modifications.
* **modifyAncestor**: Adjusts ancestor node pointers or values when necessary.
* **modifyTreeKey**: Updates a particular key within a node.
* **modifyIndex**: Alters an index in the tree structure to reflect changes.
* **changeValues**: Updates values associated with nodes or records.

### B-Tree Administration
* **createBtree**: Establishes a new B-tree index.
* **openBtree**: Opens an existing B-tree for operations.
* **closeBtree**: Closes an active B-tree.
* **deleteBtree**: Permanently removes a B-tree index.
* **initIndexManager** / **shutdownIndexManager**: Start and terminate the index management system.
* **setFunction**: Configures function pointers or attributes within the tree structure.

### Statistics and Metadata
* **getNumNodes**: Returns the total number of nodes.
* **getNumEntries**: Returns the overall count of entries.
* **getKeyType**: Retrieves the data type of keys in the B-tree.

### Scanning Functions
* **openTreeScan**: Initiates a sequential scan of the B-tree.
* **nextEntry**: Retrieves the next entry during an ongoing scan.
* **closeTreeScan**: Terminates an active scan.

## Design Considerations
* **Modularity**: Functions are clearly grouped by operation, simplifying maintenance and future updates.
**Efficiency & Scalability**: Optimized to handle large data volumes with high performance across insertions, deletions, and searches.
* **Robustness**: Integrated node management and update mechanisms ensure data consistency during complex operations.
* **Ease of Administration**: Straightforward administrative functions simplify the entire lifecycle of the B-tree, from creation to deletion.
