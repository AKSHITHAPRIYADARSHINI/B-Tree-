#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "btree_mgr.h"
#include "storage_mgr.h"
#include "buffer_mgr.h"

// Global scan variables
int scanNodeCount = 0;
BT_ScanHandle *scanPointer = NULL;

typedef struct file_Metadata {
    int rootpage_Number;
    int number_of_pageNodes;
    int entry_Number;
    int keyType;
    int maxEntriesPerPage;
} file_Metadata;


// Metadata structure for the B+-tree
typedef struct BtreeMetadata {
    int rootPageNum;      // Page number of the root node
    int nodeCount;        // Total number of nodes in the tree
    int entryCount;       // Total number of entries in the tree
    int maxKeysPerNode;   // Maximum number of keys per node (order-1)
} BtreeMetadata;

// Node structure for B+-tree
typedef struct NodePage {
    int pageNum;          // Page number where this node is stored
    bool isLeaf;          // Whether this node is a leaf node
    int parentNode;       // Page number of parent node (-1 for root)
    int keyCount;         // Number of keys currently in the node
    int *keys;            // Array of keys
    union {
        int *childNodes;  // Array of child node page numbers (for internal nodes)
        float *recordPtrs; // Array of record pointers (for leaf nodes)
    } pointers;
} NodePage;


typedef struct tree_DS {
    SM_FileHandle fileHandler;
    file_Metadata fMD;
    BM_PageHandle* pageHandler;
    BM_BufferPool* bufferManager;
} tree_DS;





typedef struct data {
    float left;
    int key;
    float right;
} data;


typedef struct page_struct_data {
    int leaf;
    int entry_number;
    int parent_Node;
    int page_Number;
    float *pointer_to_pages; 
    int *keys; 
} page_struct_data;


// Structure to manage B+-tree
typedef struct BtreeManager {
    SM_FileHandle fileHandle;       // File handle for the index file
    BM_BufferPool *bufferPool;      // Buffer pool for caching pages
    BM_PageHandle *pageHandle;      // Page handle for operations
    BtreeMetadata metadata;         // Metadata about the B+-tree
} BtreeManager;

// Structure for scan operations
typedef struct ScanManager {
    int *leafPages;                 // Array of leaf page numbers
    int leafPageCount;              // Total number of leaf pages
    int currentPage;                // Current page being scanned
    int currentPosition;            // Current position in the page
    int nextLeafIndex;              // Next leaf page index
    NodePage currentPageData;       // Current page data
    bool pageLoaded;                // Whether current page is loaded
} ScanManager;

// Helper function declarations
RC serializeNodePage(NodePage *node, char *data);
RC deserializeNodePage(NodePage *node, char *data);
RC readNodeFromDisk(BtreeManager *manager, int pageNum, NodePage *node);
RC writeNodeToDisk(BtreeManager *manager, NodePage *node);
NodePage findLeafNode(BtreeManager *manager, int key);
RC splitLeafNode(BtreeManager *manager, NodePage *node, int key, RID rid, int *promoKey, int *leftChild, int *rightChild);
RC splitInternalNode(BtreeManager *manager, NodePage *node, int key, int leftChild, int rightChild, int *promoKey, int *newLeftChild, int *newRightChild);
RC insertIntoParent(BtreeManager *manager, int nodePageNum, int key, int leftChild, int rightChild);
RC collectLeafPages(BtreeManager *manager, int startPage, int *leafPages, int *count);
void traverseTree(BtreeManager *manager, NodePage node, int *nodeOrder, int *count);

// Implementation of B+-tree manager functions

RC initIndexManager(void *mgmtData) {
    // Initialize storage manager
    initStorageManager();
    return RC_OK;
}

RC shutdownIndexManager() {
    // Free any global resources
    return RC_OK;
}

RC createBtree(char *idxId, DataType keyType, int n) {
    if (keyType != DT_INT) {
        return RC_IM_KEY_NOT_FOUND; // Only INT keys supported
    }
    
    if (n <= 0) {
        return RC_IM_N_TO_LAGE; // Invalid order
    }
    
    // Create and open the page file
    RC result;
    if ((result = createPageFile(idxId)) != RC_OK)
        return result;
        
    SM_FileHandle fileHandle;
    if ((result = openPageFile(idxId, &fileHandle)) != RC_OK)
        return result;
    
    // Create metadata page
    char metadataPage[PAGE_SIZE];
    memset(metadataPage, 0, PAGE_SIZE);
    
    BtreeMetadata *metadata = (BtreeMetadata *)metadataPage;
    metadata->rootPageNum = 1;        // Root is page 1
    metadata->nodeCount = 1;          // Initially just the root
    metadata->entryCount = 0;         // No entries yet
    metadata->maxKeysPerNode = n - 1; // n is the order of B-tree
    
    // Write metadata page (page 0)
    if ((result = writeBlock(0, &fileHandle, metadataPage)) != RC_OK)
        return result;
    
    // Create root node page (page 1)
    char rootPage[PAGE_SIZE];
    memset(rootPage, 0, PAGE_SIZE);
    
    NodePage root;
    root.pageNum = 1;
    root.isLeaf = true;
    root.parentNode = -1;
    root.keyCount = 0;
    root.keys = calloc(n - 1, sizeof(int));
    root.pointers.recordPtrs = calloc(n, sizeof(float));
    
    // Serialize and write root page
    serializeNodePage(&root, rootPage);
    if ((result = writeBlock(1, &fileHandle, rootPage)) != RC_OK) {
        free(root.keys);
        free(root.pointers.recordPtrs);
        return result;
    }
    
    // Cleanup
    free(root.keys);
    free(root.pointers.recordPtrs);
    closePageFile(&fileHandle);
    
    return RC_OK;
}

RC openBtree(BTreeHandle **tree, char *idxId) {
    // Allocate tree handle
    *tree = malloc(sizeof(BTreeHandle));
    (*tree)->idxId = strdup(idxId);
    (*tree)->keyType = DT_INT;
    
    // Allocate manager data
    BtreeManager *manager = malloc(sizeof(BtreeManager));
    
    // Initialize buffer pool
    manager->bufferPool = malloc(sizeof(BM_BufferPool));
    manager->pageHandle = malloc(sizeof(BM_PageHandle));
    
    // Open the page file via buffer pool
    initBufferPool(manager->bufferPool, idxId, 50, RS_LRU, NULL);
    
    // Read metadata from page 0
    pinPage(manager->bufferPool, manager->pageHandle, 0);
    BtreeMetadata *metadata = (BtreeMetadata *)(manager->pageHandle->data);
    
    // Copy metadata to our structure
    manager->metadata.rootPageNum = metadata->rootPageNum;
    manager->metadata.nodeCount = metadata->nodeCount;
    manager->metadata.entryCount = metadata->entryCount;
    manager->metadata.maxKeysPerNode = metadata->maxKeysPerNode;
    
    // Unpin the page
    unpinPage(manager->bufferPool, manager->pageHandle);
    
    // Set the manager as the tree's management data
    (*tree)->mgmtData = manager;
    
    return RC_OK;
}

RC closeBtree(BTreeHandle *tree) {
    BtreeManager *manager = (BtreeManager *)tree->mgmtData;
    
    // Update metadata before closing
    pinPage(manager->bufferPool, manager->pageHandle, 0);
    BtreeMetadata *metadata = (BtreeMetadata *)(manager->pageHandle->data);
    
    metadata->rootPageNum = manager->metadata.rootPageNum;
    metadata->nodeCount = manager->metadata.nodeCount;
    metadata->entryCount = manager->metadata.entryCount;
    metadata->maxKeysPerNode = manager->metadata.maxKeysPerNode;
    
    markDirty(manager->bufferPool, manager->pageHandle);
    unpinPage(manager->bufferPool, manager->pageHandle);
    
    // Force flush all pages to disk
    forceFlushPool(manager->bufferPool);
    
    // Shutdown buffer pool
    shutdownBufferPool(manager->bufferPool);
    
    // Free allocated memory
    free(manager->bufferPool);
    free(manager->pageHandle);
    free(manager);
    free(tree->idxId);
    free(tree);
    
    return RC_OK;
}

RC deleteBtree(char *idxId) {
    // Simply delete the page file
    return destroyPageFile(idxId);
}

// Information access methods
RC getNumNodes(BTreeHandle *tree, int *result) {
    BtreeManager *manager = (BtreeManager *)tree->mgmtData;
    *result = manager->metadata.nodeCount;
    return RC_OK;
}

RC getNumEntries(BTreeHandle *tree, int *result) {
    BtreeManager *manager = (BtreeManager *)tree->mgmtData;
    *result = manager->metadata.entryCount;
    return RC_OK;
}

RC getKeyType(BTreeHandle *tree, DataType *result) {
    *result = tree->keyType;
    return RC_OK;
}

// Key operations
RC findKey(BTreeHandle *tree, Value *key, RID *result) {
    if (key->dt != DT_INT)
        return RC_IM_KEY_NOT_FOUND;
        
    BtreeManager *manager = (BtreeManager *)tree->mgmtData;
    
    // Find appropriate leaf node
    NodePage leafNode = findLeafNode(manager, key->v.intV);
    
    // Search for key in leaf node with consistent RID handling
    for (int i = 0; i < leafNode.keyCount; i++) {
        if (leafNode.keys[i] == key->v.intV) {
            // Found key, extract RID information consistently
            float ptr = leafNode.pointers.recordPtrs[i];
            int encodedValue = round(ptr * 10); // Use rounding for consistent results
            result->page = encodedValue / 10;
            result->slot = encodedValue % 10;
            
            // Clean up
            free(leafNode.keys);
            free(leafNode.pointers.recordPtrs);
            
            return RC_OK;
        }
    }
    
    // Not found
    free(leafNode.keys);
    free(leafNode.pointers.recordPtrs);
    return RC_IM_KEY_NOT_FOUND;
}

page_struct_data findLeafPageforInsertion(BM_BufferPool* bufferManager, BM_PageHandle* pageHandler, page_struct_data root, int key) {
    if (root.leaf) {
        return root;
    } else {
        if (key < root.keys[0]) {
            int pageSearchNumber = round(root.pointer_to_pages[0] * 10) / 10;
            page_struct_data searchPage;
            readPageData(bufferManager, pageHandler, &searchPage, pageSearchNumber);
            return findLeafPageforInsertion(bufferManager, pageHandler, searchPage, key);
        } else {
            int foundPage = 0;
            size_t index;
            for (index = 0; index < root.entry_number - 1; index++) {
                if (key >= root.keys[index] && key < root.keys[index + 1]) {
                    page_struct_data searchInPage;
                    foundPage = 1;
                    int pageSearchNumber = round(root.pointer_to_pages[index + 1] * 10) / 10;
                    readPageData(bufferManager, pageHandler, &searchInPage, pageSearchNumber);
                    return findLeafPageforInsertion(bufferManager, pageHandler, searchInPage, key);
                }
            }
            if (!foundPage) {
                int pageSearchNumber = round(root.pointer_to_pages[root.entry_number] * 10) / 10;
                page_struct_data searchPage;
                readPageData(bufferManager, pageHandler, &searchPage, pageSearchNumber);
                return findLeafPageforInsertion(bufferManager, pageHandler, searchPage, key);
            }
        }
    }
    // Fallback (should not be reached); return root as a default.
    return root;
}

RC insertKey (BTreeHandle *tree, Value *key, RID rid){
    BM_PageHandle *pageHandler = ((tree_DS*)tree->mgmtData)->pageHandler;
    BM_BufferPool *bufferManager = ((tree_DS*)tree->mgmtData)->bufferManager;
    SM_FileHandle fileHandler = ((tree_DS*)tree->mgmtData)->fileHandler;

    int maxEntry = ((tree_DS*)tree->mgmtData)->fMD.maxEntriesPerPage;
    int curNumOfNode = ((tree_DS*)tree->mgmtData)->fMD.number_of_pageNodes;
    int rootPgNum = ((tree_DS*)tree->mgmtData)->fMD.rootpage_Number;
    
    page_struct_data rootPage;
    readPageData(bufferManager, pageHandler, &rootPage, rootPgNum);

    page_struct_data insertionPage;
    insertionPage = findLeafPageforInsertion(bufferManager, pageHandler, rootPage, key->v.intV);

    if(newkeyAndPtrToLeaf(&insertionPage, key->v.intV, rid) == RC_IM_KEY_ALREADY_EXISTS){
        return RC_IM_KEY_ALREADY_EXISTS;
    }
    
    if(insertionPage.entry_number > maxEntry){ // overflow => split the leaf
        int counter = 0;
        float *newNodechildren = (float *)malloc(10 * sizeof(float));
        int *newNodeKeys = (int *)malloc(10 * sizeof(int));
        
        // Right child gets keys from index = ceil(total/2)+1 ... entry_number-1.
        for (size_t i = (int)ceil((double)insertionPage.entry_number / 2) + 1; 
             i < insertionPage.entry_number; i++){
            newNodechildren[counter] = insertionPage.pointer_to_pages[i];
            newNodeKeys[counter] = insertionPage.keys[i];
            counter++;
        }
        newNodechildren[counter] = -1;
        
        counter = 0;
        int *oldNodeKeys = (int *)malloc(10 * sizeof(int));
        float *oldNodeChildren = (float *)malloc(10 * sizeof(float));
        // Left child gets keys from index = 0 .. ceil(total/2) inclusive.
        for (size_t i = 0; i <= (int)ceil((double)insertionPage.entry_number / 2); i++){
            oldNodeKeys[counter] = insertionPage.keys[i];
            oldNodeChildren[counter] = insertionPage.pointer_to_pages[i];
            counter++;
        }
        oldNodeChildren[counter] = -1;
        
        ensureCapacity(curNumOfNode + 2, &fileHandler);
        curNumOfNode += 1;
        ((tree_DS*)tree->mgmtData)->fMD.number_of_pageNodes++;

        // Build right child.
        page_struct_data rightChild;
        rightChild.page_Number = curNumOfNode;
        rightChild.leaf = 1;
        rightChild.pointer_to_pages = newNodechildren;
        rightChild.entry_number = (int)floor((maxEntry + 1) / 2);
        rightChild.keys = newNodeKeys;
        // *** FIX: If no parent exists, set parent's pointer to -1 instead of 3.
        if (insertionPage.parent_Node == -1)
            rightChild.parent_Node = -1;
        else
            rightChild.parent_Node = insertionPage.parent_Node;

        {
            char *dataHolder;
            allocate_Memory(&dataHolder);
            prepareContentWrite(&rightChild, dataHolder);
            writetoBuffer(bufferManager, pageHandler, dataHolder, rightChild.page_Number);
            free_Memory(&dataHolder);
        }

        // Build left child.
        page_struct_data leftChild;
        leftChild.leaf = 1;
        leftChild.page_Number = insertionPage.page_Number;
        leftChild.entry_number = (int)ceil((maxEntry + 1) / 2) + 1;
        leftChild.keys = oldNodeKeys;
        leftChild.pointer_to_pages = oldNodeChildren;
        if (insertionPage.parent_Node == -1)
            leftChild.parent_Node = -1;
        else
            leftChild.parent_Node = insertionPage.parent_Node;
        
        {
            char *dataHolder;
            allocate_Memory(&dataHolder);
            prepareContentWrite(&leftChild, dataHolder);
            writetoBuffer(bufferManager, pageHandler, dataHolder, leftChild.page_Number);
            free_Memory(&dataHolder);
        }
        
        int parentPage = insertionPage.parent_Node;
        data keyData;
        keyData.left = leftChild.page_Number;
        keyData.key = newNodeKeys[0];  // Promotion key: first key of right child.
        keyData.right = rightChild.page_Number;
        
        updateParentPointer(tree, rightChild);
        propagatesplitUp(tree, parentPage, keyData);
    }
    else {
        char *dataHolder = malloc(500);
        allocate_Memory(&dataHolder);
        prepareContentWrite(&insertionPage, dataHolder);
        writetoBuffer(bufferManager, pageHandler, dataHolder, insertionPage.page_Number);
        free_Memory(&dataHolder);
    }
    
    // Ensure fMD is initialized and entry_Number is defined
    if (tree->mgmtData != NULL) {
        tree_DS *treeData = (tree_DS*)tree->mgmtData;
        if (treeData->fMD.entry_Number >= 0) { // Check if entry_Number is valid
            treeData->fMD.entry_Number++;
        } else {
            // Handle error: entry_Number is not initialized
        }
    } else {
        // Handle error: mgmtData is NULL
    }
    
    forceFlushPool(bufferManager);
    return RC_OK;
}


RC propagatesplitUp(BTreeHandle *tree, int pgNumb, data keyData) {
    BM_BufferPool *bufferManager = ((tree_DS*)tree->mgmtData)->bufferManager;
    BM_PageHandle *pageHandler = ((tree_DS*)tree->mgmtData)->pageHandler;
    SM_FileHandle fileHandler = ((tree_DS*)tree->mgmtData)->fileHandler;
    
    int maxEntity = ((tree_DS*)tree->mgmtData)->fMD.maxEntriesPerPage;
    int curNumOfNodes = ((tree_DS*)tree->mgmtData)->fMD.number_of_pageNodes;
    
    // If parent exists, update that node.
    if(pgNumb != -1) {
        page_struct_data newPageToAdd;
        readPageData(bufferManager, pageHandler, &newPageToAdd, pgNumb);
        insertKeyPointer(&newPageToAdd, keyData);
        
        if(newPageToAdd.entry_number > maxEntity) { // if node overflows
            float *oldNodeChildren = (float *)malloc(10 * sizeof(float));
            int count = 0, *oldNodeKeys = (int *)malloc(10 * sizeof(int));
            size_t index = 0;
            while(index < (int)ceil((double)newPageToAdd.entry_number / 2)) {
                oldNodeKeys[count] = newPageToAdd.keys[index];
                oldNodeChildren[count] = newPageToAdd.pointer_to_pages[index];
                count++;
                index++;
            }
            oldNodeChildren[count] = newPageToAdd.pointer_to_pages[count];
            count++;

            int count2 = 0;
            int *keysForNewNode = (int *)malloc(10 * sizeof(int));
            float *childrenForNewNode = (float *)malloc(10 * sizeof(float));
            index = count;
            while(index < newPageToAdd.entry_number + 2) {
                keysForNewNode[count2] = newPageToAdd.keys[index];
                childrenForNewNode[count2] = newPageToAdd.pointer_to_pages[index];
                count2++;
                index++;
            }
            childrenForNewNode[count2] = newPageToAdd.pointer_to_pages[count];

            ensureCapacity(curNumOfNodes + 2, &fileHandler);
            curNumOfNodes += 1;
            ((tree_DS*)tree->mgmtData)->fMD.number_of_pageNodes++;

            // Build right child (for internal node split).
            page_struct_data pRChild;
            pRChild.leaf = 0;
            pRChild.page_Number = curNumOfNodes;
            pRChild.entry_number = (int)floor((maxEntity + 1) / 2);
            pRChild.keys = keysForNewNode;
            pRChild.pointer_to_pages = childrenForNewNode;
            pRChild.parent_Node = newPageToAdd.parent_Node;

            char *dataStr;
            allocate_Memory(&dataStr);
            prepareContentWrite(&pRChild, dataStr);
            writetoBuffer(bufferManager, pageHandler, dataStr, pRChild.page_Number);
            free_Memory(&dataStr);

            // Build left child.
            page_struct_data pLChild;
            pLChild.leaf = 0;
            pLChild.page_Number = newPageToAdd.page_Number;
            pLChild.entry_number = (int)floor((maxEntity + 1) / 2);
            pLChild.keys = oldNodeKeys;
            pLChild.pointer_to_pages = oldNodeChildren;
            pLChild.parent_Node = newPageToAdd.parent_Node;

            allocate_Memory(&dataStr);
            prepareContentWrite(&pLChild, dataStr);
            writetoBuffer(bufferManager, pageHandler, dataStr, pLChild.page_Number);
            free_Memory(&dataStr);

            int pgNum = newPageToAdd.parent_Node;
            float left = pLChild.page_Number;
            float right = pRChild.page_Number;

            data kdata;
            kdata.key = newPageToAdd.keys[(int)ceil((double)(maxEntity + 1)/2)];  // Promotion key from original
            kdata.left = left;
            kdata.right = right;

            updateParentPointer(tree, pRChild);
            propagatesplitUp(tree, pgNum, kdata);
        } else {
            char *dataString;
            allocate_Memory(&dataString);
            prepareContentWrite(&newPageToAdd, dataString);
            writetoBuffer(bufferManager, pageHandler, dataString, newPageToAdd.page_Number);
            free_Memory(&dataString);
            return RC_OK;
        }
    }
    else {
        // Create new root node.
        int curNumOfNodes = ((tree_DS*)tree->mgmtData)->fMD.number_of_pageNodes;
        ensureCapacity(curNumOfNodes + 2, &fileHandler);

        page_struct_data newRoot;
        newRoot.page_Number = curNumOfNodes + 1;

        int *keysofNewRoot = (int *)malloc(10 * sizeof(int));
        keysofNewRoot[0] = keyData.key;

        float *childrenofNewRoot = (float *)malloc(10 * sizeof(float));
        childrenofNewRoot[0] = keyData.left;
        childrenofNewRoot[1] = keyData.right;

        newRoot.keys = keysofNewRoot;
        newRoot.pointer_to_pages = childrenofNewRoot;
        newRoot.entry_number = 1;
        newRoot.parent_Node = -1;
        newRoot.leaf = 0;

        ((tree_DS*)tree->mgmtData)->fMD.number_of_pageNodes++;
        ((tree_DS*)tree->mgmtData)->fMD.rootpage_Number = newRoot.page_Number;

        char *dataString;
        allocate_Memory(&dataString);
        prepareContentWrite(&newRoot, dataString);
        writetoBuffer(bufferManager, pageHandler, dataString, newRoot.page_Number);
        free_Memory(&dataString);

        updateParentPointer(tree, newRoot);
    }
    return RC_OK;
}


RC deleteKey(BTreeHandle *tree, Value *key) {
    if (key->dt != DT_INT)
        return RC_IM_KEY_NOT_FOUND;
        
    BtreeManager *manager = (BtreeManager *)tree->mgmtData;
    
    // Find leaf node containing the key
    NodePage leafNode = findLeafNode(manager, key->v.intV);
    
    // Search for key in leaf node
    int keyPos = -1;
    for (int i = 0; i < leafNode.keyCount; i++) {
        if (leafNode.keys[i] == key->v.intV) {
            keyPos = i;
            break;
        }
    }
    
    // Key not found
    if (keyPos == -1) {
        free(leafNode.keys);
        free(leafNode.pointers.recordPtrs);
        return RC_IM_KEY_NOT_FOUND;
    }
    
    // Remove key by shifting remaining keys and pointers
    for (int i = keyPos; i < leafNode.keyCount - 1; i++) {
        leafNode.keys[i] = leafNode.keys[i+1];
        leafNode.pointers.recordPtrs[i] = leafNode.pointers.recordPtrs[i+1];
    }
    
    leafNode.keyCount--;
    
    // Write updated node back to disk
    writeNodeToDisk(manager, &leafNode);
    
    // Update entry count
    manager->metadata.entryCount--;
    
    // Clean up
    free(leafNode.keys);
    free(leafNode.pointers.recordPtrs);
    
    return RC_OK;
}

RC openTreeScan(BTreeHandle *tree, BT_ScanHandle **handle) {
    BtreeManager *manager = (BtreeManager *)tree->mgmtData;
    
    // Allocate scan handle and management data
    *handle = malloc(sizeof(BT_ScanHandle));
    ScanManager *scanManager = malloc(sizeof(ScanManager));
    
    // Initialize scan manager
    scanManager->leafPages = malloc(100 * sizeof(int)); // Arbitrary limit
    scanManager->leafPageCount = 0;
    scanManager->currentPage = 0;
    scanManager->currentPosition = 0;
    scanManager->nextLeafIndex = 0;
    scanManager->pageLoaded = false;
    
    // Collect all leaf pages
    NodePage rootNode;
    readNodeFromDisk(manager, manager->metadata.rootPageNum, &rootNode);
    collectLeafPages(manager, manager->metadata.rootPageNum, scanManager->leafPages, &scanManager->leafPageCount);
    
    // Set the initial current page
    if (scanManager->leafPageCount > 0) {
        scanManager->currentPage = scanManager->leafPages[0];
        scanManager->nextLeafIndex = 1;
    }
    
    // Load the first page if available
    if (scanManager->leafPageCount > 0) {
        readNodeFromDisk(manager, scanManager->currentPage, &scanManager->currentPageData);
        scanManager->pageLoaded = true;
    }
    
    // Set the handle information
    (*handle)->tree = tree;
    (*handle)->mgmtData = scanManager;
    scanPointer = *handle;
    
    free(rootNode.keys);
    if (rootNode.isLeaf)
        free(rootNode.pointers.recordPtrs);
    else
        free(rootNode.pointers.childNodes);
    
    return RC_OK;
}

RC nextEntry(BT_ScanHandle *handle, RID *result) {
    ScanManager *scanManager = (ScanManager *)handle->mgmtData;
    
    // Check if we've reached the end of all pages
    if (scanManager->nextLeafIndex == -1 && scanManager->currentPosition >= scanManager->currentPageData.keyCount) {
        return RC_IM_NO_MORE_ENTRIES;
    }
    
    // Check if we need to load the next page
    if (scanManager->currentPosition >= scanManager->currentPageData.keyCount) {
        // Check if there are more pages to scan
        if (scanManager->nextLeafIndex >= scanManager->leafPageCount) {
            scanManager->nextLeafIndex = -1;
            return RC_IM_NO_MORE_ENTRIES;
        }
        
        // Load the next page
        scanManager->currentPage = scanManager->leafPages[scanManager->nextLeafIndex++];
        scanManager->currentPosition = 0;
        
        // Free previous page data
        free(scanManager->currentPageData.keys);
        free(scanManager->currentPageData.pointers.recordPtrs);
        
        // Load new page data
        BtreeManager *manager = (BtreeManager *)handle->tree->mgmtData;
        readNodeFromDisk(manager, scanManager->currentPage, &scanManager->currentPageData);
        
        // Check if the new page is empty
        if (scanManager->currentPageData.keyCount == 0) {
            return nextEntry(handle, result);
        }
    }
    
    // Get the current entry
    float ptr = scanManager->currentPageData.pointers.recordPtrs[scanManager->currentPosition];
    int encoded = round(ptr * 10);
    result->page = encoded / 10;
    result->slot = encoded % 10;
    
    // Advance position for next call
    scanManager->currentPosition++;
    
    return RC_OK;
}

RC closeTreeScan(BT_ScanHandle *handle) {
    ScanManager *scanManager = (ScanManager *)handle->mgmtData;
    
    // Clean up scan resources
    free(scanManager->leafPages);
    
    if (scanManager->pageLoaded) {
        free(scanManager->currentPageData.keys);
        free(scanManager->currentPageData.pointers.recordPtrs);
    }
    
    free(scanManager);
    free(handle);
    scanPointer = NULL;
    
    return RC_OK;
}

char *printTree(BTreeHandle *tree) {
    BtreeManager *manager = (BtreeManager *)tree->mgmtData;
    char *result = malloc(10000); // Arbitrary size
    char tmp[1000];
    result[0] = '\0';
    
    // Collect all nodes in a depth-first pre-order traversal
    int *visitOrder = malloc(manager->metadata.nodeCount * sizeof(int));
    int visitCount = 0;
    
    // Perform the traversal starting from the root
    NodePage rootNode;
    readNodeFromDisk(manager, manager->metadata.rootPageNum, &rootNode);
    
    // Start traversal with the rootNode
    traverseTree(manager, rootNode, visitOrder, &visitCount);
    
    // Create mapping from page numbers to positions in traversal order
    int *pageToPos = malloc((manager->metadata.nodeCount + 2) * sizeof(int));
    for (int i = 0; i < visitCount; i++) {
        pageToPos[visitOrder[i]] = i;
    }
    
    // Now visit the nodes again and print them
    for (int i = 0; i < visitCount; i++) {
        NodePage node;
        readNodeFromDisk(manager, visitOrder[i], &node);
        
        // Start the node representation
        sprintf(tmp, "(%d)[", i);
        strcat(result, tmp);
        
        // For leaf nodes
        if (node.isLeaf) {
            for (int j = 0; j < node.keyCount; j++) {
                float ptr = node.pointers.recordPtrs[j];
                int encoded = round(ptr * 10);
                int page = encoded / 10;
                int slot = encoded % 10;
                
                // Print key and RID
                sprintf(tmp, "%d.%d,%d", page, slot, node.keys[j]);
                strcat(result, tmp);
                
                // Add comma if not the last entry
                if (j < node.keyCount - 1) {
                    strcat(result, ",");
                }
            }
        }
        // For internal nodes
        else {
            for (int j = 0; j < node.keyCount; j++) {
                // Print pointer to child
                sprintf(tmp, "%d,%d,", pageToPos[node.pointers.childNodes[j]], node.keys[j]);
                strcat(result, tmp);
            }
            
            // Last pointer
            sprintf(tmp, "%d", pageToPos[node.pointers.childNodes[node.keyCount]]);
            strcat(result, tmp);
        }
        
        // End the node representation
        strcat(result, "]\n");
        
        // Clean up
        free(node.keys);
        if (node.isLeaf)
            free(node.pointers.recordPtrs);
        else
            free(node.pointers.childNodes);
    }
    
    // Clean up
    free(visitOrder);
    free(pageToPos);
    free(rootNode.keys);
    if (rootNode.isLeaf)
        free(rootNode.pointers.recordPtrs);
    else
        free(rootNode.pointers.childNodes);
    
    return result;
}

// Helper function implementations

RC serializeNodePage(NodePage *node, char *data) {
    int offset = 0;
    
    // Store page number
    memcpy(data + offset, &node->pageNum, sizeof(int));
    offset += sizeof(int);
    
    // Store isLeaf
    memcpy(data + offset, &node->isLeaf, sizeof(bool));
    offset += sizeof(bool);
    
    // Store parent node
    memcpy(data + offset, &node->parentNode, sizeof(int));
    offset += sizeof(int);
    
    // Store key count
    memcpy(data + offset, &node->keyCount, sizeof(int));
    offset += sizeof(int);
    
    // Store keys
    for (int i = 0; i < node->keyCount; i++) {
        memcpy(data + offset, &node->keys[i], sizeof(int));
        offset += sizeof(int);
    }
    
    // Store pointers
    if (node->isLeaf) {
        for (int i = 0; i < node->keyCount; i++) {
            memcpy(data + offset, &node->pointers.recordPtrs[i], sizeof(float));
            offset += sizeof(float);
        }
    } else {
        for (int i = 0; i <= node->keyCount; i++) {
            memcpy(data + offset, &node->pointers.childNodes[i], sizeof(int));
            offset += sizeof(int);
        }
    }
    
    return RC_OK;
}

RC deserializeNodePage(NodePage *node, char *data) {
    int offset = 0;
    
    // Read page number
    memcpy(&node->pageNum, data + offset, sizeof(int));
    offset += sizeof(int);
    
    // Read isLeaf
    memcpy(&node->isLeaf, data + offset, sizeof(bool));
    offset += sizeof(bool);
    
    // Read parent node
    memcpy(&node->parentNode, data + offset, sizeof(int));
    offset += sizeof(int);
    
    // Read key count
    memcpy(&node->keyCount, data + offset, sizeof(int));
    offset += sizeof(int);
    
    // Allocate memory for keys
    node->keys = malloc((node->keyCount + 5) * sizeof(int)); // Extra space for insertions
    
    // Read keys
    for (int i = 0; i < node->keyCount; i++) {
        memcpy(&node->keys[i], data + offset, sizeof(int));
        offset += sizeof(int);
    }
    
    // Allocate and read pointers
    if (node->isLeaf) {
        node->pointers.recordPtrs = malloc((node->keyCount + 5) * sizeof(float));
        for (int i = 0; i < node->keyCount; i++) {
            memcpy(&node->pointers.recordPtrs[i], data + offset, sizeof(float));
            offset += sizeof(float);
        }
    } else {
        node->pointers.childNodes = malloc((node->keyCount + 6) * sizeof(int));
        for (int i = 0; i <= node->keyCount; i++) {
            memcpy(&node->pointers.childNodes[i], data + offset, sizeof(int));
            offset += sizeof(int);
        }
    }
    
    return RC_OK;
}

RC readNodeFromDisk(BtreeManager *manager, int pageNum, NodePage *node) {
    // Pin the page
    pinPage(manager->bufferPool, manager->pageHandle, pageNum);
    
    // Deserialize the page data
    deserializeNodePage(node, manager->pageHandle->data);
    
    // Unpin the page
    unpinPage(manager->bufferPool, manager->pageHandle);
    
    return RC_OK;
}

RC writeNodeToDisk(BtreeManager *manager, NodePage *node) {
    // Pin the page
    pinPage(manager->bufferPool, manager->pageHandle, node->pageNum);
    
    // Serialize the node data
    serializeNodePage(node, manager->pageHandle->data);
    
    // Mark page as dirty and unpin
    markDirty(manager->bufferPool, manager->pageHandle);
    unpinPage(manager->bufferPool, manager->pageHandle);
    
    return RC_OK;
}

NodePage findLeafNode(BtreeManager *manager, int key) {
    // Start from the root
    NodePage current;
    memset(&current, 0, sizeof(NodePage)); // Initialize with zeros
    
    if (readNodeFromDisk(manager, manager->metadata.rootPageNum, &current) != RC_OK) {
        // Return empty node on error
        return current;
    }
    
    // Traverse down until reaching a leaf
    while (!current.isLeaf && current.pointers.childNodes != NULL) {
        int i = 0;
        while (i < current.keyCount && key >= current.keys[i]) {
            i++;
        }
        
        if (i < 0 || i > current.keyCount) { // Safety check
            break;
        }
        
        int nextPageNum = current.pointers.childNodes[i];
        
        // Free memory before moving to next node
        if (current.keys != NULL) {
            free(current.keys);
            current.keys = NULL;
        }
        
        if (current.pointers.childNodes != NULL) {
            free(current.pointers.childNodes);
            current.pointers.childNodes = NULL;
        }
        
        // Read the next node
        if (readNodeFromDisk(manager, nextPageNum, &current) != RC_OK) {
            break;
        }
    }
    
    return current;
}

RC splitLeafNode(BtreeManager *manager, NodePage *node, int key, RID rid, int *promoKey, int *leftChild, int *rightChild) {
    // Safety checks
    if (manager == NULL || node == NULL || promoKey == NULL || leftChild == NULL || rightChild == NULL) {
        return RC_ERROR;
    }
    
    if (node->keys == NULL || node->pointers.recordPtrs == NULL) {
        return RC_ERROR;
    }
    
    // Calculate split points
    int maxKeys = manager->metadata.maxKeysPerNode;
    int splitPos;
    
    // For even n, left node gets the extra key
    if (maxKeys % 2 == 0) {
        splitPos = (maxKeys + 1) / 2;
    } else {
        splitPos = maxKeys / 2;
    }
    
    // Create temporary arrays including the new key
    int *tempKeys = malloc((maxKeys + 1) * sizeof(int));
    float *tempPtrs = malloc((maxKeys + 1) * sizeof(float));
    
    // Copy existing keys and pointers
    int i, j;
    for (i = 0, j = 0; i < node->keyCount; i++, j++) {
        if (j == splitPos && key < node->keys[i]) {
            tempKeys[j] = key;
            tempPtrs[j] = (float)(rid.page * 10 + rid.slot) / 10.0;
            i--;
        } else {
            tempKeys[j] = node->keys[i];
            tempPtrs[j] = node->pointers.recordPtrs[i];
        }
    }
    
    // Handle case where new key goes at the end
    if (j <= maxKeys) {
        tempKeys[j] = key;
        tempPtrs[j] = (float)(rid.page * 10 + rid.slot) / 10.0;
        j++;
    }
    
    // Update left node (original node)
    node->keyCount = splitPos;
    memcpy(node->keys, tempKeys, splitPos * sizeof(int));
    memcpy(node->pointers.recordPtrs, tempPtrs, splitPos * sizeof(float));
    
    // Create new right node
    NodePage rightNode;
    rightNode.pageNum = manager->metadata.nodeCount + 1;
    rightNode.isLeaf = true;
    rightNode.parentNode = node->parentNode;
    rightNode.keyCount = j - splitPos;
    rightNode.keys = malloc((maxKeys + 1) * sizeof(int));
    rightNode.pointers.recordPtrs = malloc((maxKeys + 1) * sizeof(float));
    
    // Copy keys and pointers to right node
    memcpy(rightNode.keys, tempKeys + splitPos, rightNode.keyCount * sizeof(int));
    memcpy(rightNode.pointers.recordPtrs, tempPtrs + splitPos, rightNode.keyCount * sizeof(float));
    
    // Update metadata and write nodes to disk
    manager->metadata.nodeCount++;
    writeNodeToDisk(manager, node);
    writeNodeToDisk(manager, &rightNode);

    // Set return values
    *promoKey = rightNode.keys[0]; // Smallest key in right node
    *leftChild = node->pageNum;    // Page number of left node
    *rightChild = rightNode.pageNum; // Page number of right node
    
    // Clean up
    free(tempKeys);
    free(tempPtrs);
    free(rightNode.keys);
    free(rightNode.pointers.recordPtrs);
    
    return RC_OK;
}

RC splitInternalNode(BtreeManager *manager, NodePage *node, int key, int leftChild, int rightChild, int *promoKey, int *newLeftChild, int *newRightChild) {
    // Calculate split points
    int maxKeys = manager->metadata.maxKeysPerNode;
    int totalKeys = node->keyCount + 1; // Including the new key
    int midPos;
    
    // For odd n and splitting non-leaf, middle key goes to parent
    // and is taken from the right node
    if (maxKeys % 2 == 1) {
        midPos = totalKeys / 2;
    } else {
        midPos = totalKeys / 2 - 1;
    }
    
    // Create temporary arrays including the new key
    int *tempKeys = malloc(totalKeys * sizeof(int));
    int *tempChildren = malloc((totalKeys + 1) * sizeof(int));
    
    // Copy and merge existing keys with new key
    int i = 0, j = 0;
    bool insertedNewKey = false;
    
    // Insert children and keys in order
    for (i = 0; i <= node->keyCount; i++) {
        if (!insertedNewKey && (i == node->keyCount || key < node->keys[i])) {
            // Insert the new key and its children
            if (i > 0) tempKeys[i-1] = key;
            tempChildren[i] = rightChild;
            insertedNewKey = true;
            
            // Handle the case where we're adding the new key at the end
            if (i == node->keyCount) {
                tempChildren[i+1] = -1; // No more children
                break;
            }
            
            // We've inserted the new data, so keep the current node data
            tempChildren[i+1] = node->pointers.childNodes[i];
            if (i < node->keyCount) tempKeys[i] = node->keys[i];
        } else {
            // Copy existing data
            tempChildren[i] = node->pointers.childNodes[i];
            if (i < node->keyCount) tempKeys[i] = node->keys[i];
        }
    }
    
    // Determine which key goes to parent
    *promoKey = tempKeys[midPos];
    
    // Update the left node (original node)
    node->keyCount = midPos;
    for (i = 0; i < midPos; i++) {
        node->keys[i] = tempKeys[i];
    }
    for (i = 0; i <= midPos; i++) {
        node->pointers.childNodes[i] = tempChildren[i];
    }
    
    // Create new right node
    NodePage rightNode;
    rightNode.pageNum = manager->metadata.nodeCount + 1;
    rightNode.isLeaf = false;
    rightNode.parentNode = node->parentNode;
    rightNode.keyCount = totalKeys - midPos - 1;
    rightNode.keys = malloc(maxKeys * sizeof(int));
    rightNode.pointers.childNodes = malloc((maxKeys + 1) * sizeof(int));
    
    // Copy keys and children to right node
    for (i = 0, j = midPos + 1; j < totalKeys; i++, j++) {
        rightNode.keys[i] = tempKeys[j];
    }
    for (i = 0, j = midPos + 1; j <= totalKeys; i++, j++) {
        rightNode.pointers.childNodes[i] = tempChildren[j];
        
        // Update parent pointers in children
        if (tempChildren[j] != -1) {
            NodePage childNode;
            readNodeFromDisk(manager, tempChildren[j], &childNode);
            childNode.parentNode = rightNode.pageNum;
            writeNodeToDisk(manager, &childNode);
            
            // Clean up
            free(childNode.keys);
            if (childNode.isLeaf)
                free(childNode.pointers.recordPtrs);
            else
                free(childNode.pointers.childNodes);
        }
    }
    
    // Update metadata and write nodes to disk
    manager->metadata.nodeCount++;
    writeNodeToDisk(manager, node);
    writeNodeToDisk(manager, &rightNode);
    
    // Set return values
    *newLeftChild = node->pageNum;
    *newRightChild = rightNode.pageNum;
    
    // Clean up
    free(tempKeys);
    free(tempChildren);
    free(rightNode.keys);
    free(rightNode.pointers.childNodes);
    
    return RC_OK;
}

RC insertIntoParent(BtreeManager *manager, int nodePageNum, int key, int leftChild, int rightChild) {
    // Handle case where node is root
    if (nodePageNum == -1) {
        // Create new root
        NodePage newRoot;
        newRoot.pageNum = manager->metadata.nodeCount + 1;
        newRoot.isLeaf = false;
        newRoot.parentNode = -1;
        newRoot.keyCount = 1;
        newRoot.keys = malloc(manager->metadata.maxKeysPerNode * sizeof(int));
        newRoot.pointers.childNodes = malloc((manager->metadata.maxKeysPerNode + 1) * sizeof(int));
        
        // Set root's key and children
        newRoot.keys[0] = key;
        newRoot.pointers.childNodes[0] = leftChild;
        newRoot.pointers.childNodes[1] = rightChild;
        
        // Update child nodes' parent pointers
        NodePage leftNode, rightNode;
        readNodeFromDisk(manager, leftChild, &leftNode);
        readNodeFromDisk(manager, rightChild, &rightNode);
        
        leftNode.parentNode = newRoot.pageNum;
        rightNode.parentNode = newRoot.pageNum;
        
        writeNodeToDisk(manager, &leftNode);
        writeNodeToDisk(manager, &rightNode);
        
        // Update root in metadata
        manager->metadata.rootPageNum = newRoot.pageNum;
        manager->metadata.nodeCount++;
        
        // Write new root to disk
        writeNodeToDisk(manager, &newRoot);
        
        // Clean up
        free(newRoot.keys);
        free(newRoot.pointers.childNodes);
        free(leftNode.keys);
        free(rightNode.keys);
        
        if (leftNode.isLeaf) {
            free(leftNode.pointers.recordPtrs);
            free(rightNode.pointers.recordPtrs);
        } else {
            free(leftNode.pointers.childNodes);
            free(rightNode.pointers.childNodes);
        }
        
        return RC_OK;
    }
    
    // Load parent node
    NodePage parentNode;
    readNodeFromDisk(manager, nodePageNum, &parentNode);
    
    // Check if parent has space
    if (parentNode.keyCount < manager->metadata.maxKeysPerNode) {
        // Find position to insert
        int pos = 0;
        while (pos < parentNode.keyCount && parentNode.keys[pos] < key)
            pos++;
            
        // Shift existing keys and pointers
        for (int i = parentNode.keyCount; i > pos; i--) {
            parentNode.keys[i] = parentNode.keys[i-1];
        }
        for (int i = parentNode.keyCount + 1; i > pos + 1; i--) {
            parentNode.pointers.childNodes[i] = parentNode.pointers.childNodes[i-1];
        }
        
        // Insert new key and pointer
        parentNode.keys[pos] = key;
        parentNode.pointers.childNodes[pos+1] = rightChild;
        parentNode.keyCount++;
        
        // Write updated node back to disk
        writeNodeToDisk(manager, &parentNode);
        
        // Clean up
        free(parentNode.keys);
        free(parentNode.pointers.childNodes);
    }
    else {
        // Need to split the parent node
        int promoKey, newLeftChild, newRightChild;
        
        if (splitInternalNode(manager, &parentNode, key, leftChild, rightChild, &promoKey, &newLeftChild, &newRightChild) != RC_OK) {
            free(parentNode.keys);
            free(parentNode.pointers.childNodes);
            return RC_ERROR;
        }
        
        // Insert the promotion key into the grandparent
        insertIntoParent(manager, parentNode.parentNode, promoKey, newLeftChild, newRightChild);
        
        // Clean up
        free(parentNode.keys);
        free(parentNode.pointers.childNodes);
    }
    
    return RC_OK;
}

RC collectLeafPages(BtreeManager *manager, int startPage, int *leafPages, int *count) {
    if (manager == NULL || leafPages == NULL || count == NULL) {
        return RC_ERROR;
    }
    
    // Read node from disk
    NodePage node;
    memset(&node, 0, sizeof(NodePage)); // Initialize with zeros
    
    if (readNodeFromDisk(manager, startPage, &node) != RC_OK) {
        return RC_ERROR;
    }
    
    // If leaf, add to list
    if (node.isLeaf) {
        if (*count >= 0) { // Safety check
            leafPages[*count] = node.pageNum;
            (*count)++;
        }
    }
    // Otherwise, recurse for all children
    else if (node.pointers.childNodes != NULL) {
        for (int i = 0; i <= node.keyCount && i >= 0; i++) { // Safety checks
            int childPageNum = node.pointers.childNodes[i];
            if (childPageNum >= 0) { // Safety check
                collectLeafPages(manager, childPageNum, leafPages, count);
            }
        }
    }
    
    // Clean up
    if (node.keys != NULL) {
        free(node.keys);
        node.keys = NULL;
    }
    
    if (node.isLeaf) {
        if (node.pointers.recordPtrs != NULL) {
            free(node.pointers.recordPtrs);
            node.pointers.recordPtrs = NULL;
        }
    } else {
        if (node.pointers.childNodes != NULL) {
            free(node.pointers.childNodes);
            node.pointers.childNodes = NULL;
        }
    }
    
    return RC_OK;
}

void traverseTree(BtreeManager *manager, NodePage node, int *nodeOrder, int *count) {
    // Add current node to the order (with safety check)
    if (nodeOrder != NULL && count != NULL && *count >= 0) {
        nodeOrder[(*count)++] = node.pageNum;
    }
    
    // If not a leaf, visit all children
    if (!node.isLeaf && node.pointers.childNodes != NULL) {
        for (int i = 0; i <= node.keyCount && i >= 0; i++) {
            NodePage childNode;
            memset(&childNode, 0, sizeof(NodePage)); // Initialize to prevent garbage values
            
            if (readNodeFromDisk(manager, node.pointers.childNodes[i], &childNode) == RC_OK) {
                traverseTree(manager, childNode, nodeOrder, count);
                
                // Clean up
                if (childNode.keys != NULL) {
                    free(childNode.keys);
                    childNode.keys = NULL;
                }
                
                if (childNode.isLeaf) {
                    if (childNode.pointers.recordPtrs != NULL) {
                        free(childNode.pointers.recordPtrs);
                        childNode.pointers.recordPtrs = NULL;
                    }
                } else {
                    if (childNode.pointers.childNodes != NULL) {
                        free(childNode.pointers.childNodes);
                        childNode.pointers.childNodes = NULL;
                    }
                }
            }
        }
    }
}